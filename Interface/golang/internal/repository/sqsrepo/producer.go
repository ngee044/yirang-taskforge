// Package sqsrepo publishes job request messages to the SQS FIFO queue.
package sqsrepo

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"strconv"
	"time"

	awssdk "github.com/aws/aws-sdk-go-v2/aws"
	"github.com/aws/aws-sdk-go-v2/service/sqs"
	"github.com/aws/aws-sdk-go-v2/service/sqs/types"
)

// operationTimeout bounds every SQS call. Without it a stalled queue endpoint
// blocks the request handler indefinitely (the SDK default has no deadline).
const operationTimeout = 5 * time.Second

// Producer sends messages to a fixed queue URL.
type Producer struct {
	client   *sqs.Client
	queueURL string
}

// New creates a Producer that sends messages to queueURL.
func New(client *sqs.Client, queueURL string) *Producer {
	return &Producer{client: client, queueURL: queueURL}
}

// Enqueue publishes the message body with the given FIFO message group.
// A lost reply leaves the outbox intact. Recovery uses the same FIFO deduplication ID.
func (p *Producer) Enqueue(ctx context.Context, body, messageGroupID, jobID string) (bool, error) {
	ctx, cancel := context.WithTimeout(ctx, operationTimeout)
	defer cancel()

	sent, err := p.client.SendMessage(ctx, &sqs.SendMessageInput{
		QueueUrl:               awssdk.String(p.queueURL),
		MessageBody:            awssdk.String(body),
		MessageGroupId:         awssdk.String(messageGroupID),
		MessageDeduplicationId: awssdk.String(jobID),
	}, func(options *sqs.Options) { options.RetryMaxAttempts = 1 })
	if err == nil && sent != nil && sent.MessageId != nil && *sent.MessageId != "" {
		return true, nil
	}
	if confirmedRejection(err) {
		return false, fmt.Errorf("send message: %w", err)
	}
	slog.Warn("queue delivery unconfirmed", "job_id", jobID)
	return false, nil
}

// An unreadable reply or throttled request does not confirm a rejection.
func confirmedRejection(err error) bool {
	var response interface{ HTTPStatusCode() int }
	var serviceError interface{ ErrorCode() string }
	if !errors.As(err, &response) || !errors.As(err, &serviceError) {
		return false
	}
	status := response.HTTPStatusCode()
	if status < 400 || status >= 500 || status == 408 || status == 429 {
		return false
	}
	switch serviceError.ErrorCode() {
	case "", "Unknown", "UnknownError", strconv.Itoa(status),
		"RequestTimeout", "RequestTimeoutException", "InternalError",
		"RequestThrottled", "RequestThrottledException", "Throttling",
		"ThrottlingException", "ThrottledException", "TooManyRequestsException",
		"KmsThrottled", "KMS.ThrottlingException", "RequestLimitExceeded", "SlowDown":
		return false
	}
	return true
}

// Ping verifies the queue is reachable.
func (p *Producer) Ping(ctx context.Context) error {
	ctx, cancel := context.WithTimeout(ctx, operationTimeout)
	defer cancel()

	_, err := p.client.GetQueueAttributes(ctx, &sqs.GetQueueAttributesInput{
		QueueUrl:       awssdk.String(p.queueURL),
		AttributeNames: []types.QueueAttributeName{types.QueueAttributeNameQueueArn},
	})
	if err != nil {
		return fmt.Errorf("get queue attributes: %w", err)
	}
	return nil
}
