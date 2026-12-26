package handlers

import (
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"

	"github.com/gin-gonic/gin"
	"github.com/gin-gonic/gin/binding"

	"github.com/ngee044/yirang-taskforge/Interface/golang/internal/response"
)

func TestCreateJobDTOTimeoutSec(t *testing.T) {
	cases := []struct {
		name    string
		body    string
		wantErr bool
		want    *float64
	}{
		{name: "absent", body: `{"task_name":"wordcount"}`},
		{name: "null", body: `{"task_name":"wordcount","timeout_sec":null}`},
		{name: "in range", body: `{"task_name":"wordcount","timeout_sec":30}`, want: intPtr(30)},
		{name: "integer value", body: `{"task_name":"wordcount","timeout_sec":30.0}`, want: intPtr(30)},
		{name: "exponent", body: `{"task_name":"wordcount","timeout_sec":3e1}`, want: intPtr(30)},
		{name: "zero", body: `{"task_name":"wordcount","timeout_sec":0}`, wantErr: true},
		{name: "above max", body: `{"task_name":"wordcount","timeout_sec":3601}`, wantErr: true},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			var dto createJobDTO
			err := binding.JSON.BindBody([]byte(tc.body), &dto)
			if tc.wantErr {
				if err == nil {
					t.Fatalf("expected binding error for %s", tc.body)
				}
				return
			}
			if err != nil {
				t.Fatalf("unexpected binding error: %v", err)
			}
			if (dto.TimeoutSec == nil) != (tc.want == nil) || (tc.want != nil && *dto.TimeoutSec != *tc.want) {
				t.Fatalf("TimeoutSec = %v, want %v", dto.TimeoutSec, tc.want)
			}
		})
	}
}

func TestCreateRejectsInvalidFields(t *testing.T) {
	router := gin.New()
	router.POST("/jobs", NewJobsHandler(nil).Create)
	for _, tc := range []struct{ field, body string }{
		{"task_name", `{"task_name":"wordcount\u0000other"}`},
		{"arguments", `{"task_name":"wordcount","arguments":null}`},
		{"input_files", `{"task_name":"wordcount","input_files":null}`},
	} {
		t.Run(tc.field, func(t *testing.T) {
			recorder := httptest.NewRecorder()
			req := httptest.NewRequest(http.MethodPost, "/jobs", strings.NewReader(tc.body))
			req.Header.Set("Content-Type", "application/json")
			router.ServeHTTP(recorder, req)
			var body response.Envelope
			if err := json.Unmarshal(recorder.Body.Bytes(), &body); err != nil {
				t.Fatal(err)
			}
			if recorder.Code != http.StatusBadRequest || body.Error == nil ||
				body.Error.Code != "invalid_request" || !strings.Contains(body.Error.Message, tc.field) {
				t.Fatalf("unexpected rejection: %d %s", recorder.Code, recorder.Body)
			}
		})
	}
}

func TestValidJobID(t *testing.T) {
	for _, tc := range []struct {
		name, id string
		want     bool
	}{
		{"canonical", "07519548-6bcf-4a3e-9f2e-1c9c26b40f11", true},
		{"uppercase", "07519548-6BCF-4A3E-9F2E-1C9C26B40F11", true},
		{"no hyphens", "075195486bcf4a3e9f2e1c9c26b40f11", false},
		{"braces", "{07519548-6bcf-4a3e-9f2e-1c9c26b40f11}", false},
		{"urn", "urn:uuid:07519548-6bcf-4a3e-9f2e-1c9c26b40f11", false},
		{"reserved key", "task_catalog", false},
	} {
		t.Run(tc.name, func(t *testing.T) {
			if got := validJobID(tc.id); got != tc.want {
				t.Fatalf("validJobID(%q) = %v, want %v", tc.id, got, tc.want)
			}
		})
	}
}

func intPtr(v float64) *float64 { return &v }
