package config

import "testing"

func TestRedisDB(t *testing.T) {
	t.Setenv("SQS_REQUEST_QUEUE_URL", "http://localhost/queue.fifo")
	for _, tc := range []struct {
		name, value string
		valid       bool
	}{
		{"default", "", true},
		{"zero", "0", true},
		{"positive", "15", true},
		{"negative", "-1", false},
	} {
		t.Run(tc.name, func(t *testing.T) {
			t.Setenv("REDIS_DB", tc.value)
			cfg, err := Load()
			if err != nil {
				t.Fatal(err)
			}
			if err := cfg.Validate(); (err == nil) != tc.valid {
				t.Fatalf("Validate() = %v, want valid=%v", err, tc.valid)
			}
		})
	}
}
