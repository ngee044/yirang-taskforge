// Package handlers maps HTTP requests onto the job service.
package handlers

import (
	"errors"
	"log/slog"
	"net/http"
	"strings"

	"github.com/gin-gonic/gin"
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
	Arguments  []*string      `json:"arguments"`
	InputFiles []inputFileDTO `json:"input_files"`
	// A pointer lets an explicit 0 reach gte=1; with a plain int omitempty treats 0 as absent.
	TimeoutSec *int `json:"timeout_sec" binding:"omitempty,gte=1,lte=3600"`
}

// Create handles POST /api/v1/jobs and replies 202 with presigned upload URLs.
func (h *JobsHandler) Create(c *gin.Context) {
	// Omitted arrays stay empty. JSON null resets a slice or an argument pointer to nil.
	dto := createJobDTO{Arguments: []*string{}, InputFiles: []inputFileDTO{}}
	if err := c.ShouldBindJSON(&dto); err != nil {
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

	filenames := make([]string, 0, len(dto.InputFiles))
	seen := make(map[string]bool, len(dto.InputFiles))
	for _, file := range dto.InputFiles {
		if !validFilename(file.Filename) || seen[file.Filename] {
			response.Error(c, http.StatusBadRequest, "invalid_filename",
				"input filenames must be valid and unique")
			return
		}
		seen[file.Filename] = true
		filenames = append(filenames, file.Filename)
	}

	timeoutSec := 0
	if dto.TimeoutSec != nil {
		timeoutSec = *dto.TimeoutSec
	}

	result, err := h.jobs.CreateJob(c.Request.Context(), service.CreateJobInput{
		TaskName:   dto.TaskName,
		Arguments:  arguments,
		InputFiles: filenames,
		TimeoutSec: timeoutSec,
	})
	if err != nil {
		slog.Error("create job failed", "error", err)
		response.Error(c, http.StatusInternalServerError, "create_failed", "cannot enqueue job")
		return
	}

	slog.Info("job enqueued", "job_id", result.JobID, "task_name", dto.TaskName, "inputs", len(filenames))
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
func validJobID(jobID string) bool {
	_, err := uuid.Parse(jobID)
	return err == nil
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
