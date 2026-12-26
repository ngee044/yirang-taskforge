// Package handlers maps HTTP requests onto the job service.
package handlers

import (
	"bytes"
	"encoding/json"
	"errors"
	"io"
	"log/slog"
	"math"
	"net/http"
	"strconv"
	"strings"
	"unicode/utf8"

	"github.com/gin-gonic/gin"
	"github.com/gin-gonic/gin/binding"
	"github.com/google/uuid"

	"github.com/ngee044/yirang-taskforge/Interface/golang/internal/response"
	"github.com/ngee044/yirang-taskforge/Interface/golang/internal/service"
)

// JobsHandler exposes POST /jobs and GET /jobs/:job_id.
type JobsHandler struct {
	jobs *service.JobService
}

// NewJobsHandler creates a JobsHandler backed by the given JobService.
func NewJobsHandler(jobs *service.JobService) *JobsHandler {
	return &JobsHandler{jobs: jobs}
}

type inputFileDTO struct {
	Filename string `json:"filename"`
}

type createJobDTO struct {
	TaskName   string         `json:"task_name" binding:"required,max=128"`
	Arguments  []*string      `json:"arguments" binding:"max=64"`
	InputFiles []inputFileDTO `json:"input_files" binding:"max=32"`
	// A pointer lets an explicit 0 reach gte=1; with a plain int omitempty treats 0 as absent.
	TimeoutSec *float64 `json:"timeout_sec" binding:"omitempty,gte=1,lte=3600"`
}

// Create handles POST /api/v1/jobs and replies 202 with presigned upload URLs.
func (h *JobsHandler) Create(c *gin.Context) {
	// Omitted arrays stay empty. JSON null resets a slice or an argument pointer to nil.
	dto := createJobDTO{Arguments: []*string{}, InputFiles: []inputFileDTO{}}
	// Read the whole bounded body, including trailing whitespace and chunked requests.
	body, err := io.ReadAll(http.MaxBytesReader(c.Writer, c.Request.Body, 64<<10))
	var tooLarge *http.MaxBytesError
	if errors.As(err, &tooLarge) {
		response.Error(c, http.StatusRequestEntityTooLarge, "request_too_large", "request exceeds 65536 bytes")
		return
	}
	// Match the other parsers' UTF-8 BOM handling after counting all request bytes.
	body = bytes.TrimPrefix(body, []byte("\xef\xbb\xbf"))
	if err != nil || !json.Valid(body) || !validUnicode(body) {
		response.Error(c, http.StatusBadRequest, "invalid_request", "request body is invalid")
		return
	}
	if err := binding.JSON.BindBody(body, &dto); err != nil {
		// The binder's message names Go struct fields and types, which leaks internals (NFR-SEC-03).
		slog.Warn("create job binding failed", "error", err)
		response.Error(c, http.StatusBadRequest, "invalid_request", "request body is invalid")
		return
	}

	if strings.ContainsRune(dto.TaskName, '\x00') {
		response.Error(c, http.StatusBadRequest, "invalid_request", "task_name must not contain NUL")
		return
	}
	if dto.Arguments == nil {
		response.Error(c, http.StatusBadRequest, "invalid_request", "arguments must be an array")
		return
	}
	if dto.InputFiles == nil {
		response.Error(c, http.StatusBadRequest, "invalid_request", "input_files must be an array")
		return
	}

	arguments := make([]string, 0, len(dto.Arguments))
	for _, arg := range dto.Arguments {
		if arg == nil || strings.ContainsRune(*arg, '\x00') {
			response.Error(c, http.StatusBadRequest, "invalid_request", "arguments must be strings without NUL")
			return
		}
		arguments = append(arguments, *arg)
	}

	suffix := map[string]string{"wordcount": ".wordcount.txt", "checksum": ".sha256.txt"}[dto.TaskName]
	filenames := make([]string, 0, len(dto.InputFiles))
	seen := make(map[string]bool, len(dto.InputFiles))
	for _, file := range dto.InputFiles {
		if !validFilename(file.Filename) || len(file.Filename)+len(suffix) > 255 || seen[file.Filename] {
			response.Error(c, http.StatusBadRequest, "invalid_filename",
				"input filenames must be valid and unique")
			return
		}
		seen[file.Filename] = true
		filenames = append(filenames, file.Filename)
	}

	timeoutSec := 0
	if dto.TimeoutSec != nil {
		if *dto.TimeoutSec != math.Trunc(*dto.TimeoutSec) {
			response.Error(c, http.StatusBadRequest, "invalid_request", "timeout_sec must be an integer")
			return
		}
		timeoutSec = int(*dto.TimeoutSec)
	}

	var requestKey string
	if keys := c.Request.Header.Values("Idempotency-Key"); len(keys) > 0 {
		id, err := uuid.Parse(keys[0])
		if len(keys) != 1 || err != nil || id.Version() != 4 || id.Variant() != uuid.RFC4122 || !strings.EqualFold(id.String(), keys[0]) {
			response.Error(c, http.StatusBadRequest, "invalid_request", "Idempotency-Key must be a UUID v4")
			return
		}
		requestKey = id.String()
	}
	result, err := h.jobs.CreateJob(c.Request.Context(), service.CreateJobInput{
		RequestKey: requestKey,
		TaskName:   dto.TaskName,
		Arguments:  arguments,
		InputFiles: filenames,
		TimeoutSec: timeoutSec,
	})
	if errors.Is(err, service.ErrConflict) {
		response.Error(c, http.StatusConflict, "idempotency_conflict", err.Error())
		return
	}
	if err != nil {
		slog.Error("create job failed", "error", err)
		response.Error(c, http.StatusInternalServerError, "create_failed", "cannot enqueue job")
		return
	}

	slog.Info("job accepted", "job_id", result.JobID, "task_name", dto.TaskName, "inputs", len(filenames))
	response.Success(c, http.StatusAccepted, result)
}

// Get handles GET /api/v1/jobs/:job_id.
func (h *JobsHandler) Get(c *gin.Context) {
	jobID := c.Param("job_id")

	// Job status documents are keyed by job_id in Redis, so an unvalidated path segment
	// lets a client read any key (e.g. task_catalog) as if it were a job (contract A-2).
	if !validJobID(jobID) {
		response.Error(c, http.StatusNotFound, "job_not_found", "job not found")
		return
	}

	document, err := h.jobs.GetJob(c.Request.Context(), jobID)
	if errors.Is(err, service.ErrNotFound) {
		response.Error(c, http.StatusNotFound, "job_not_found", "job not found")
		return
	}
	if err != nil {
		slog.Error("get job failed", "job_id", jobID, "error", err)
		response.Error(c, http.StatusInternalServerError, "get_failed", "cannot read job status")
		return
	}

	response.Success(c, http.StatusOK, document)
}

// validJobID requires the UUID form issued by contract A-1. A character-class check is not
// enough: job status documents share the Redis keyspace with keys like "task_catalog", which
// would pass any [A-Za-z0-9_-] filter and be returned as if it were a job document.
// uuid.Parse also accepts the undashed, braced and URN forms, so the length is checked too.
func validJobID(jobID string) bool {
	_, err := uuid.Parse(jobID)
	return err == nil && len(jobID) == 36
}

// encoding/json silently replaces unpaired surrogates. Inspect the escapes in
// an already valid JSON document before that can change a filename or argument.
func validUnicode(body []byte) bool {
	if !utf8.Valid(body) {
		return false
	}
	for i := 0; i < len(body); i++ {
		if body[i] != '\\' {
			continue
		}
		i++
		if body[i] != 'u' {
			continue
		}
		code, _ := strconv.ParseUint(string(body[i+1:i+5]), 16, 16)
		i += 4
		if code < 0xd800 || code > 0xdfff {
			continue
		}
		if code > 0xdbff || i+6 >= len(body) || string(body[i+1:i+3]) != `\u` {
			return false
		}
		low, _ := strconv.ParseUint(string(body[i+3:i+7]), 16, 16)
		if low < 0xdc00 || low > 0xdfff {
			return false
		}
		i += 6
	}
	return true
}

// validFilename rejects empty names and path traversal attempts.
func validFilename(filename string) bool {
	if filename == "" || filename == "." || len(filename) > 255 {
		return false
	}
	if strings.ContainsAny(filename, "/\\\x00") {
		return false
	}
	if strings.Contains(filename, "..") {
		return false
	}
	return true
}
