package service

import (
	"context"
	"encoding/json"
	"errors"
	"reflect"
	"strings"
	"testing"
	"time"

	"github.com/ngee044/yirang-taskforge/Interface/golang/internal/domain"
)

type fakeS3 struct {
	keys []string
}

func (f *fakeS3) PresignPut(_ context.Context, key string, _ time.Duration) (string, error) {
	f.keys = append(f.keys, key)
	return "https://example.com/" + key, nil
}

func (f *fakeS3) Bucket() string { return "test-bucket" }

type fakeQueue struct {
	bodies    []string
	groups    []string
	ids       []string
	ambiguous bool
	err       error
	calls     *[]string
}

func (f *fakeQueue) Enqueue(_ context.Context, body, group, jobID string) (bool, error) {
	if f.calls != nil {
		*f.calls = append(*f.calls, "enqueue")
	}
	if f.err != nil {
		return false, f.err
	}
	f.bodies = append(f.bodies, body)
	f.groups = append(f.groups, group)
	f.ids = append(f.ids, jobID)
	return !f.ambiguous, nil
}

type fakeStore struct {
	values    map[string]string
	job       domain.Admission
	finished  bool
	finishErr error
	getErr    error
	setErr    error
	calls     *[]string
}

func newFakeStore() *fakeStore {
	return &fakeStore{values: map[string]string{}}
}

func (f *fakeStore) Get(_ context.Context, key string) (string, bool, error) {
	if f.getErr != nil {
		return "", false, f.getErr
	}
	value, ok := f.values[key]
	return value, ok, nil
}

func (f *fakeStore) Reserve(_ context.Context, job domain.Admission) (string, error) {
	if f.calls != nil {
		*f.calls = append(*f.calls, "reserve")
	}
	if f.setErr != nil {
		return "", f.setErr
	}
	if job.RequestKey != "" && f.job.RequestKey == job.RequestKey {
		return f.job.Replay, nil
	}
	f.job = job
	f.values[job.JobID] = job.Status
	return "", nil
}

func (f *fakeStore) Finish(_ context.Context, job domain.Admission, failure string) (bool, error) {
	if f.finishErr != nil {
		return false, f.finishErr
	}
	f.finished = true
	if f.calls != nil {
		*f.calls = append(*f.calls, "finish")
	}
	if failure != "" {
		f.values[job.JobID] = failure
	}
	return true, nil
}

func newService(s3 *fakeS3, queue *fakeQueue, store *fakeStore) *JobService {
	return NewJobService(s3, queue, store, 10*time.Minute, time.Hour, "request")
}

func TestCreateJobBuildsContractMessage(t *testing.T) {
	s3 := &fakeS3{}
	var calls []string
	queue := &fakeQueue{calls: &calls}
	store := newFakeStore()
	store.calls = &calls
	svc := newService(s3, queue, store)

	result, err := svc.CreateJob(context.Background(), CreateJobInput{
		TaskName:   "wordcount",
		Arguments:  []string{"--verbose"},
		InputFiles: []string{"a.txt", "b.txt"},
		TimeoutSec: 20,
	})
	if err != nil {
		t.Fatalf("CreateJob: %v", err)
	}

	if result.JobID == "" {
		t.Fatal("job_id must not be empty")
	}
	if len(result.UploadURLs) != 2 {
		t.Fatalf("expected 2 upload urls, got %d", len(result.UploadURLs))
	}
	for _, upload := range result.UploadURLs {
		if upload.Method != "PUT" {
			t.Errorf("upload method must be PUT, got %s", upload.Method)
		}
	}
	wantKeys := []string{"jobs/" + result.JobID + "/inputs/a.txt", "jobs/" + result.JobID + "/inputs/b.txt"}
	if !reflect.DeepEqual(s3.keys, wantKeys) {
		t.Errorf("presigned keys = %v, want %v", s3.keys, wantKeys)
	}
	if !reflect.DeepEqual(calls, []string{"reserve"}) || len(queue.bodies) != 0 {
		t.Fatalf("must wait for all inputs, got %v", calls)
	}
	var pending struct {
		Body        string
		GroupID     string `json:"group_id"`
		UploadUntil int64  `json:"upload_until"`
	}
	if err := json.Unmarshal([]byte(store.job.Pending), &pending); err != nil || pending.GroupID != "request" || pending.UploadUntil <= time.Now().Unix() {
		t.Fatalf("pending dispatch %v: %v", pending, err)
	}
	var message map[string]any
	if err := json.Unmarshal([]byte(pending.Body), &message); err != nil {
		t.Fatalf("queue message is not JSON: %v", err)
	}

	if message["mode"] != "execute" {
		t.Errorf("mode must be execute, got %v", message["mode"])
	}
	if message["job_id"] != result.JobID {
		t.Errorf("job_id mismatch: %v != %s", message["job_id"], result.JobID)
	}

	outputPrefix, _ := message["output_prefix"].(string)
	if !strings.HasPrefix(outputPrefix, "jobs/"+result.JobID+"/outputs/") {
		t.Errorf("unexpected output_prefix: %s", outputPrefix)
	}

	downloads, _ := message["download_s3"].([]any)
	if len(downloads) != 2 {
		t.Fatalf("expected 2 download entries, got %d", len(downloads))
	}
	first, _ := downloads[0].(map[string]any)
	if first["bucket"] != "test-bucket" {
		t.Errorf("bucket mismatch: %v", first["bucket"])
	}
	if first["method"] != "GET" {
		t.Errorf("download method must be GET: %v", first["method"])
	}
	if first["key"] != wantKeys[0] {
		t.Errorf("download key = %v, want %s", first["key"], wantKeys[0])
	}

	stored, found, err := store.Get(context.Background(), result.JobID)
	if err != nil || !found {
		t.Fatalf("queued status missing: %v", err)
	}
	var status map[string]any
	if err := json.Unmarshal([]byte(stored), &status); err != nil {
		t.Fatalf("status is not JSON: %v", err)
	}
	if status["status"] != "queued" {
		t.Errorf("initial status must be queued, got %v", status["status"])
	}
	if status["task_name"] != "wordcount" {
		t.Errorf("task_name mismatch: %v", status["task_name"])
	}
}

func TestCreateJobQueueFailure(t *testing.T) {
	store := newFakeStore()
	svc := newService(&fakeS3{}, &fakeQueue{err: errors.New("queue rejected")}, store)

	_, err := svc.CreateJob(context.Background(), CreateJobInput{TaskName: "wordcount"})
	if err == nil {
		t.Fatal("expected error when queue is down")
	}
	if !store.finished || !strings.Contains(store.values[store.job.JobID], `"status":"failed"`) {
		t.Fatalf("queue rejection left orphan %v", store.values)
	}
}

func TestQueueMessageAcceptsEveryValidArgument(t *testing.T) {
	queue := &fakeQueue{}
	svc := newService(&fakeS3{}, queue, newFakeStore())
	arguments := []string{strings.Repeat("<&>", 20000), "a\ufffe\uffffb"}
	if _, err := svc.CreateJob(context.Background(), CreateJobInput{TaskName: "wordcount", Arguments: arguments}); err != nil {
		t.Fatalf("CreateJob: %v", err)
	}
	body := queue.bodies[0]
	// The SQS message size limit used to be 256 KiB, and existing queues keep that value.
	if len(body) > 64*1024 || strings.ContainsAny(body, "\ufffe\uffff\n") {
		t.Fatalf("message is %d bytes or holds characters that SQS rejects", len(body))
	}
	var message struct {
		Task struct{ Arguments []string }
	}
	if err := json.Unmarshal([]byte(body), &message); err != nil || !reflect.DeepEqual(message.Task.Arguments, arguments) {
		t.Fatalf("arguments changed: %v", err)
	}
}

func TestIdempotentAdmission(t *testing.T) {
	var calls []string
	store := newFakeStore()
	store.calls = &calls
	queue := &fakeQueue{calls: &calls}
	svc := newService(&fakeS3{}, queue, store)
	in := CreateJobInput{TaskName: "wordcount", RequestKey: "test"}
	result, err := svc.CreateJob(context.Background(), in)
	if err != nil || !reflect.DeepEqual(calls, []string{"reserve", "enqueue", "finish"}) || !reflect.DeepEqual(queue.ids, []string{result.JobID}) {
		t.Fatalf("order or deduplication ID %v %v: %v", calls, queue.ids, err)
	}
	retry, err := svc.CreateJob(context.Background(), in)
	if err != nil || !reflect.DeepEqual(result, retry) || len(queue.ids) != 1 {
		t.Fatalf("retry %v, %v", retry, err)
	}
	in.TimeoutSec = 5
	if _, err := svc.CreateJob(context.Background(), in); !errors.Is(err, ErrConflict) || len(queue.ids) != 1 {
		t.Fatalf("key conflict %v", err)
	}
}

func TestRejectionWithUnconfirmedWriteKeepsJobID(t *testing.T) {
	store := newFakeStore()
	store.finishErr = context.DeadlineExceeded
	svc := newService(&fakeS3{}, &fakeQueue{err: errors.New("rejected")}, store)
	result, err := svc.CreateJob(context.Background(), CreateJobInput{TaskName: "wordcount"})
	if err != nil || result.JobID != store.job.JobID || store.finished {
		t.Fatalf("reservation missing: %v", err)
	}
}

func TestUnconfirmedJobRemainsRecoverable(t *testing.T) {
	store := newFakeStore()
	svc := newService(&fakeS3{}, &fakeQueue{ambiguous: true}, store)
	result, err := svc.CreateJob(context.Background(), CreateJobInput{TaskName: "wordcount"})
	if err != nil || store.finished || store.job.JobID != result.JobID || store.job.Pending == "" {
		t.Fatalf("outbox lost: %v", err)
	}
}

func TestGetJobNotFound(t *testing.T) {
	svc := newService(&fakeS3{}, &fakeQueue{}, newFakeStore())

	_, err := svc.GetJob(context.Background(), "missing")
	if !errors.Is(err, ErrNotFound) {
		t.Fatalf("expected ErrNotFound, got %v", err)
	}
}

func TestGetTaskCatalog(t *testing.T) {
	store := newFakeStore()
	store.values["task_catalog"] = `{"tasks":[{"name":"wordcount"}]}`
	svc := newService(&fakeS3{}, &fakeQueue{}, store)

	catalog, err := svc.GetTaskCatalog(context.Background())
	if err != nil {
		t.Fatalf("GetTaskCatalog: %v", err)
	}
	if !strings.Contains(string(catalog), "wordcount") {
		t.Errorf("catalog content unexpected: %s", catalog)
	}
}

func TestCreateJobStoreFailureDoesNotEnqueue(t *testing.T) {
	store := newFakeStore()
	store.setErr = errors.New("store unavailable")
	queue := &fakeQueue{}
	svc := newService(&fakeS3{}, queue, store)

	_, err := svc.CreateJob(context.Background(), CreateJobInput{TaskName: "wordcount"})
	if !errors.Is(err, store.setErr) {
		t.Fatalf("expected store error, got %v", err)
	}
	if len(queue.bodies) != 0 {
		t.Fatal("job was enqueued without its initial status")
	}
}

func TestGetTaskCatalogNotFound(t *testing.T) {
	svc := newService(&fakeS3{}, &fakeQueue{}, newFakeStore())
	if _, err := svc.GetTaskCatalog(context.Background()); !errors.Is(err, ErrNotFound) {
		t.Fatalf("expected ErrNotFound, got %v", err)
	}
}

func TestReadsPreserveStoreFailure(t *testing.T) {
	store := newFakeStore()
	store.getErr = errors.New("store unavailable")
	svc := newService(&fakeS3{}, &fakeQueue{}, store)

	if _, err := svc.GetJob(context.Background(), "missing"); !errors.Is(err, store.getErr) {
		t.Errorf("GetJob error = %v, want store error", err)
	}
	if _, err := svc.GetTaskCatalog(context.Background()); !errors.Is(err, store.getErr) {
		t.Errorf("GetTaskCatalog error = %v, want store error", err)
	}
}
