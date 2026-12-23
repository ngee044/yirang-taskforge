#!/bin/bash
# LocalStack ready hook: 버킷과 FIFO 요청 큐를 생성한다
set -euo pipefail

if awslocal s3 mb s3://taskforge-jobs; then
    awslocal s3api put-bucket-lifecycle-configuration --bucket taskforge-jobs \
        --lifecycle-configuration '{"Rules":[{"ID":"completion-receipts","Filter":{"Prefix":"taskforge/receipts/"},"Status":"Enabled","Expiration":{"Days":14}}]}'
fi

awslocal sqs create-queue \
    --queue-name taskforge-jobs-request.fifo \
    --attributes FifoQueue=true,ContentBasedDeduplication=true || true

echo "taskforge localstack init done"
