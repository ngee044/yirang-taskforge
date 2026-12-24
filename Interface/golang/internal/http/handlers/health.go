package handlers

import (
	"context"
	"log/slog"
	"net/http"
	"time"

	"github.com/gin-gonic/gin"
)

// Pinger is a minimal readiness probe over one dependency.
type Pinger interface {
	Ping(ctx context.Context) error
}

// HealthHandler exposes /healthz (liveness) and /readyz (readiness).
type HealthHandler struct {
	startedAt time.Time
	probes    map[string]Pinger
}

// NewHealthHandler creates a HealthHandler that checks the given readiness probes.
func NewHealthHandler(probes map[string]Pinger) *HealthHandler {
	return &HealthHandler{startedAt: time.Now(), probes: probes}
}

// Liveness handles GET /healthz.
func (h *HealthHandler) Liveness(c *gin.Context) {
	c.JSON(http.StatusOK, gin.H{
		"status":     "ok",
		"uptime_sec": time.Since(h.startedAt).Seconds(),
		"time":       time.Now().UTC().Format(time.RFC3339),
	})
}

// Readiness handles GET /readyz and checks Redis/SQS/S3 with a bounded timeout.
func (h *HealthHandler) Readiness(c *gin.Context) {
	ctx, cancel := context.WithTimeout(c.Request.Context(), 3*time.Second)
	defer cancel()

	// A stalled dependency must not use up the time left for the others.
	type outcome struct {
		name string
		err  error
	}
	outcomes := make(chan outcome, len(h.probes))
	for name, probe := range h.probes {
		go func() { outcomes <- outcome{name, probe.Ping(ctx)} }()
	}

	checks := make(map[string]string, len(h.probes))
	ready := true
	for range h.probes {
		result := <-outcomes
		if result.err != nil {
			slog.Warn("readiness check failed", "dependency", result.name, "error", result.err)
			checks[result.name] = "unavailable"
			ready = false
			continue
		}
		checks[result.name] = "ok"
	}

	status := http.StatusOK
	state := "ready"
	if !ready {
		status = http.StatusServiceUnavailable
		state = "not_ready"
	}

	c.JSON(status, gin.H{"status": state, "checks": checks})
}
