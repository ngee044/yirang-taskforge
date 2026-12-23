// Package domain defines job records shared by services and their adapters.
package domain

import "time"

// Admission bundles the initial public status and private dispatch record.
type Admission struct {
	JobID, Status, Pending, RequestKey, Replay string
	TTL                                        time.Duration
	DueMillis                                  int64
}
