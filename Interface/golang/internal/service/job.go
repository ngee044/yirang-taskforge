// Package service holds the job orchestration business logic shared by handlers.
package service

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log/slog"
	"slices"
	"strings"
	"time"

	"github.com/google/uuid"

	"github.com/ngee044/yirang-taskforge/Interface/golang/internal/domain"
)

// ErrNotFound is returned when a job or catalog document does not exist.
var ErrNotFound = errors.New("service: not found")

// ErrConflict means that an idempotency key was reused for a different request.
var ErrConflict = errors.New("idempotency key already used for another request")

type replayRecord struct {
	TaskName   string          `json:"task_name"`
	Arguments  []string        `json:"arguments"`
	Filenames  []string        `json:"filenames"`
	TimeoutSec int             `json:"timeout_sec"`
	Result     CreateJobResult `json:"result"`
}

// S3Presigner is the storage capability the job service needs.
type S3Presigner interface {
	PresignPut(ctx context.Context, key string, ttl time.Duration) (string, error)
	Bucket() string
}

// QueueProducer publishes job request messages.
type QueueProducer interface {
	Enqueue(ctx context.Context, body, messageGroupID, jobID string) (confirmed bool, err error)
}

// StatusStore reads/writes job status documents.
type StatusStore interface {
	Get(ctx context.Context, key string) (value string, found bool, err error)
	Reserve(ctx context.Context, job domain.Admission) (prior string, err error)
	Finish(ctx context.Context, job domain.Admission, failure string) (bool, error)
}

// JobService implements the create/get flows of the job API.
type JobService struct {
	s3         S3Presigner
	queue      QueueProducer
	store      StatusStore
	presignTTL time.Duration
	statusTTL  time.Duration
	groupID    string
}

// NewJobService creates a JobService wired to the given S3, queue and status store adapters.
func NewJobService(s3 S3Presigner, queue QueueProducer, store StatusStore, presignTTL, statusTTL time.Duration, groupID string) *JobService {
	return &JobService{
		s3:         s3,
		queue:      queue,
		store:      store,
		presignTTL: presignTTL,
		statusTTL:  statusTTL,
		groupID:    groupID,
	}
}

// CreateJobInput is the validated request payload.
type CreateJobInput struct {
	RequestKey string
	TaskName   string
	Arguments  []string
	InputFiles []string
	TimeoutSec int
}

// UploadURL is a presigned PUT target for one input file.
type UploadURL struct {
	Filename  string `json:"filename"`
	UploadURL string `json:"upload_url"`
	Method    string `json:"method"`
}

// CreateJobResult is returned to the client with HTTP 202.
type CreateJobResult struct {
	JobID      string      `json:"job_id"`
	UploadURLs []UploadURL `json:"upload_urls"`
}

// 계약 #1: SQS 요청 메시지 (docs/API.md)
type queueMessage struct {
	JobID        string            `json:"job_id"`
	Mode         string            `json:"mode"`
	Task         queueTask         `json:"task"`
	DownloadS3   []queueDownloadS3 `json:"download_s3"`
	OutputPrefix string            `json:"output_prefix"`
	EnqueuedAt   string            `json:"enqueued_at"`
}

type queueTask struct {
	Name       string   `json:"name"`
	Arguments  []string `json:"arguments"`
	TimeoutSec int      `json:"timeout_sec,omitempty"`
}

type queueDownloadS3 struct {
	Bucket string `json:"bucket"`
	Key    string `json:"key"`
	Method string `json:"method"`
}

const publicationWindow = 120 * time.Second

// 계약 #2: 접수 단계에서 API가 기록할 수 있는 상태입니다.
type admissionStatus struct {
	JobID         string `json:"job_id"`
	TaskName      string `json:"task_name"`
	Status        string `json:"status"`
	EnqueuedAt    string `json:"enqueued_at"`
	UpdatedAt     string `json:"updated_at"`
	FailureReason string `json:"failure_reason,omitempty"`
}

// CreateJob reserves status and dispatch atomically. The worker releases jobs
// with inputs after checking S3. Input-free jobs use the immediate send path.
func (s *JobService) CreateJob(ctx context.Context, in CreateJobInput) (*CreateJobResult, error) {
	requestKey := ""
	if in.RequestKey != "" {
		requestKey = "taskforge:request:" + in.RequestKey
		if len(in.InputFiles) > 0 {
			prior, found, err := s.store.Get(ctx, requestKey)
			if err != nil {
				return nil, err
			}
			if found {
				return previousJob(prior, in)
			}
		}
	}
	jobID := uuid.NewString()
	started := time.Now().UTC()
	now := started.Format(time.RFC3339)

	uploadURLs := make([]UploadURL, 0, len(in.InputFiles))
	downloads := make([]queueDownloadS3, 0, len(in.InputFiles))
	for _, filename := range in.InputFiles {
		key := fmt.Sprintf("jobs/%s/inputs/%s", jobID, filename)

		url, err := s.s3.PresignPut(ctx, key, s.presignTTL)
		if err != nil {
			return nil, fmt.Errorf("presign input %s: %w", filename, err)
		}

		uploadURLs = append(uploadURLs, UploadURL{Filename: filename, UploadURL: url, Method: "PUT"})
		downloads = append(downloads, queueDownloadS3{Bucket: s.s3.Bucket(), Key: key, Method: "GET"})
	}

	initial := admissionStatus{
		JobID:      jobID,
		TaskName:   in.TaskName,
		Status:     "queued",
		EnqueuedAt: now,
		UpdatedAt:  now,
	}
	status, err := json.Marshal(initial)
	if err != nil {
		return nil, fmt.Errorf("marshal status: %w", err)
	}
	message, err := encodeMessage(queueMessage{
		JobID:        jobID,
		Mode:         "execute",
		Task:         queueTask{Name: in.TaskName, Arguments: emptyIfNil(in.Arguments), TimeoutSec: in.TimeoutSec},
		DownloadS3:   downloads,
		OutputPrefix: fmt.Sprintf("jobs/%s/outputs/", jobID),
		EnqueuedAt:   now,
	})
	if err != nil {
		return nil, fmt.Errorf("marshal queue message: %w", err)
	}
	result := CreateJobResult{JobID: jobID, UploadURLs: uploadURLs}
	job := domain.Admission{JobID: jobID, Status: string(status), RequestKey: requestKey, TTL: s.statusTTL, DueMillis: started.Add(20 * time.Second).UnixMilli()}
	uploadUntil, publishUntil := int64(0), started.Add(publicationWindow).Unix()
	if len(downloads) > 0 {
		job.DueMillis = started.UnixMilli()
		uploadUntil, publishUntil = started.Add(s.presignTTL).Unix(), 0
	}
	if job.TTL > 0 {
		minTTL := publicationWindow + time.Minute
		if len(downloads) > 0 {
			minTTL += s.presignTTL
		}
		job.TTL = max(job.TTL, minTTL)
	}
	pending, err := json.Marshal(map[string]any{"body": message, "group_id": s.groupID, "upload_until": uploadUntil, "publish_until": publishUntil})
	if err != nil {
		return nil, err
	}
	job.Pending = string(pending)
	if in.RequestKey != "" {
		replay, err := json.Marshal(replayRecord{in.TaskName, emptyIfNil(in.Arguments), emptyIfNil(in.InputFiles), in.TimeoutSec, result})
		if err != nil {
			return nil, err
		}
		job.Replay = string(replay)
	}
	prior, err := s.store.Reserve(ctx, job)
	if err != nil {
		return nil, fmt.Errorf("reserve job: %w", err)
	}
	if prior != "" {
		return previousJob(prior, in)
	}
	if len(downloads) == 0 {
		confirmed, sendErr := s.queue.Enqueue(ctx, message, s.groupID, jobID)
		if confirmed || sendErr != nil {
			failure := ""
			if sendErr != nil {
				initial.Status = "failed"
				initial.UpdatedAt = time.Now().UTC().Format(time.RFC3339)
				initial.FailureReason = "queue rejected request"
				failed, err := json.Marshal(initial)
				if err != nil {
					return nil, err
				}
				failure = string(failed)
			}
			// Finish the reservation even when the client has already disconnected.
			applied, err := s.store.Finish(context.WithoutCancel(ctx), job, failure)
			if err != nil {
				slog.Warn("dispatch confirmation deferred", "job_id", jobID)
			}
			if applied && sendErr != nil {
				return nil, fmt.Errorf("enqueue job: %w", sendErr)
			}
		}
	}
	return &result, nil
}

// SQS does not accept U+FFFE or U+FFFF in a message body, so they travel as JSON escapes.
var queueText = strings.NewReplacer("\ufffe", `\ufffe`, "\uffff", `\uffff`)

// encodeMessage leaves HTML characters as they are. Escaping them makes a message
// up to six times larger, and a valid request could then exceed the SQS size limit.
func encodeMessage(message queueMessage) (string, error) {
	var body strings.Builder
	encoder := json.NewEncoder(&body)
	encoder.SetEscapeHTML(false)
	if err := encoder.Encode(message); err != nil {
		return "", err
	}
	return queueText.Replace(strings.TrimSuffix(body.String(), "\n")), nil
}

func previousJob(prior string, in CreateJobInput) (*CreateJobResult, error) {
	var previous replayRecord
	if err := json.Unmarshal([]byte(prior), &previous); err != nil {
		return nil, fmt.Errorf("decode prior job: %w", err)
	}
	if previous.TaskName != in.TaskName || previous.TimeoutSec != in.TimeoutSec || !slices.Equal(previous.Arguments, in.Arguments) || !slices.Equal(previous.Filenames, in.InputFiles) {
		return nil, ErrConflict
	}
	if id, err := uuid.Parse(previous.Result.JobID); err != nil || id.String() != previous.Result.JobID || id.Version() != 4 || id.Variant() != uuid.RFC4122 || previous.Result.UploadURLs == nil || len(previous.Result.UploadURLs) != len(in.InputFiles) {
		return nil, errors.New("invalid stored response")
	}
	for i, upload := range previous.Result.UploadURLs {
		if upload.Filename != in.InputFiles[i] || upload.Method != "PUT" || upload.UploadURL == "" {
			return nil, errors.New("invalid stored upload")
		}
	}
	return &previous.Result, nil
}

// GetJob returns the raw status document stored by the worker.
func (s *JobService) GetJob(ctx context.Context, jobID string) (json.RawMessage, error) {
	value, found, err := s.store.Get(ctx, jobID)
	if err != nil {
		return nil, err
	}
	if !found {
		return nil, ErrNotFound
	}

	if !json.Valid([]byte(value)) {
		return nil, fmt.Errorf("job %s status document is not valid JSON", jobID)
	}
	return json.RawMessage(value), nil
}

// GetTaskCatalog returns the whitelist catalog uploaded by the worker.
func (s *JobService) GetTaskCatalog(ctx context.Context) (json.RawMessage, error) {
	value, found, err := s.store.Get(ctx, "task_catalog")
	if err != nil {
		return nil, err
	}
	if !found {
		return nil, ErrNotFound
	}

	if !json.Valid([]byte(value)) {
		return nil, errors.New("task catalog document is not valid JSON")
	}
	return json.RawMessage(value), nil
}

func emptyIfNil(values []string) []string {
	if values == nil {
		return []string{}
	}
	return values
}
