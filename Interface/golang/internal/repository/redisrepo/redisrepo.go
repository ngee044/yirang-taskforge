// Package redisrepo wraps Redis reads/writes for job status documents.
package redisrepo

import (
	"context"
	"errors"
	"fmt"
	"time"

	"github.com/redis/go-redis/v9"

	"github.com/ngee044/yirang-taskforge/Interface/golang/internal/domain"
)

const operationTimeout = 2 * time.Second

// Repository provides bounded-timeout access to Redis.
type Repository struct {
	client *redis.Client
}

// New creates a Repository connected to the Redis server at addr.
func New(addr string, db int, password string) *Repository {
	return &Repository{
		client: redis.NewClient(&redis.Options{
			Addr:     addr,
			DB:       db,
			Password: password,
			// Without this, go-redis ignores ctx deadlines for socket I/O and falls back to the
			// 3s default ReadTimeout, so operationTimeout would never take effect.
			ContextTimeoutEnabled: true,
			// A connection that died without FIN/RST still looks healthy and costs one request its
			// whole timeout, so drop idle connections before many requests can meet one.
			ConnMaxIdleTime: 5 * time.Second,
			// CLIENT SETINFO spends a round trip of the first request's operationTimeout.
			DisableIdentity: true,
		}),
	}
}

// Get returns the raw value and whether the key exists, separately from I/O errors.
func (r *Repository) Get(ctx context.Context, key string) (string, bool, error) {
	ctx, cancel := context.WithTimeout(ctx, operationTimeout)
	defer cancel()

	value, err := r.client.Get(ctx, key).Result()
	if errors.Is(err, redis.Nil) {
		return "", false, nil
	}
	if err != nil {
		return "", false, fmt.Errorf("redis get: %w", err)
	}
	return value, true, nil
}

// go-redis resends a command when the connection drops before the reply arrives.
// An admission that is already stored succeeds again instead of colliding with itself.
const reserveScript = `
if redis.call('GET', KEYS[2]) == ARGV[3] then return '' end
if KEYS[4] then
    local prior = redis.call('GET', KEYS[4])
    if prior == '' then return redis.error_reply('invalid stored response') end
    if prior then return prior end
end
if redis.call('EXISTS', KEYS[1]) == 1 then return redis.error_reply('job id collision') end
redis.call('ZADD', KEYS[3], ARGV[4], KEYS[1])
redis.call('SET', KEYS[2], ARGV[3])
redis.call('SET', KEYS[1], ARGV[1])
if tonumber(ARGV[2]) > 0 then redis.call('EXPIRE', KEYS[1], ARGV[2]) end
if KEYS[4] then
    redis.call('SET', KEYS[4], ARGV[5], 'EX', tonumber(ARGV[2]) > 0 and ARGV[2] or 86400)
end
return ''`

const finishScript = `
if redis.call('GET', KEYS[2]) ~= ARGV[1] then return 0 end
if ARGV[3] ~= '' then
    if redis.call('GET', KEYS[1]) ~= ARGV[2] then return 0 end
    redis.call('SET', KEYS[1], ARGV[3], 'KEEPTTL')
    if KEYS[4] and redis.call('GET', KEYS[4]) == ARGV[4] then redis.call('DEL', KEYS[4]) end
end
redis.call('DEL', KEYS[2])
redis.call('ZREM', KEYS[3], KEYS[1])
return 1`

func keys(job domain.Admission) []string {
	names := []string{job.JobID, "taskforge:pending:" + job.JobID, "taskforge:dispatch"}
	if job.RequestKey != "" {
		names = append(names, job.RequestKey)
	}
	return names
}

// Reserve registers a new job or returns the previous response for this request key.
func (r *Repository) Reserve(ctx context.Context, job domain.Admission) (string, error) {
	ctx, cancel := context.WithTimeout(ctx, operationTimeout)
	defer cancel()
	return r.client.Eval(ctx, reserveScript, keys(job), job.Status, int64(job.TTL/time.Second), job.Pending, job.DueMillis, job.Replay).Text()
}

// Finish only replaces the original queued document. A fast worker may already own it.
func (r *Repository) Finish(ctx context.Context, job domain.Admission, failure string) (bool, error) {
	ctx, cancel := context.WithTimeout(ctx, operationTimeout)
	defer cancel()
	changed, err := r.client.Eval(ctx, finishScript, keys(job), job.Pending, job.Status, failure, job.Replay).Int64()
	return changed == 1, err
}

// Ping verifies connectivity.
func (r *Repository) Ping(ctx context.Context) error {
	ctx, cancel := context.WithTimeout(ctx, operationTimeout)
	defer cancel()

	if err := r.client.Ping(ctx).Err(); err != nil {
		return fmt.Errorf("redis ping: %w", err)
	}
	return nil
}

// Close releases the underlying connection pool.
func (r *Repository) Close() error {
	return r.client.Close()
}
