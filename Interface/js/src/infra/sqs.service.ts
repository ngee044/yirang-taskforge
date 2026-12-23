import { Injectable } from '@nestjs/common';
import { ConfigService } from '@nestjs/config';
import {
  GetQueueAttributesCommand,
  SendMessageCommand,
  SQSClient,
  SQSServiceException,
} from '@aws-sdk/client-sqs';
import { NodeHttpHandler } from '@smithy/node-http-handler';

import { AppConfig } from '../config/configuration';
import {
  AWS_CONNECTION_TIMEOUT_MS,
  AWS_OPERATION_TIMEOUT_MS,
  AWS_REQUEST_TIMEOUT_MS,
} from './timeouts';

const TRANSIENT_ERRORS = new Set([
  'RequestTimeout',
  'RequestTimeoutException',
  'InternalError',
  'RequestThrottled',
  'RequestThrottledException',
  'Throttling',
  'ThrottlingException',
  'ThrottledException',
  'TooManyRequestsException',
  'KmsThrottled',
  'RequestLimitExceeded',
  'SlowDown',
]);

// SQS FIFO 발행 어댑터. 복구 발행도 같은 작업 ID로 중복을 제거합니다.
@Injectable()
export class SqsService {
  private readonly client: SQSClient;
  private readonly queueUrl: string;

  constructor(config: ConfigService<AppConfig, true>) {
    const endpoint = config.get('awsEndpointUrl', { infer: true });
    this.queueUrl = config.get('sqsRequestQueueUrl', { infer: true });

    this.client = new SQSClient({
      region: config.get('awsRegion', { infer: true }),
      // 첫 송신의 결과가 불명확하면 워커가 동일한 작업 ID로 재시도합니다.
      maxAttempts: 1,
      // requestTimeout만 지정하면 @smithy/node-http-handler는 경고 로그만 남기고 계속 대기하므로
      // throwOnRequestTimeout으로 실제 중단시킨다
      requestHandler: new NodeHttpHandler({
        connectionTimeout: AWS_CONNECTION_TIMEOUT_MS,
        requestTimeout: AWS_REQUEST_TIMEOUT_MS,
        throwOnRequestTimeout: true,
      }),
      ...(endpoint ? { endpoint } : {}),
    });
  }

  async enqueue(body: string, messageGroupId: string, jobId: string): Promise<boolean> {
    try {
      const result = await this.client.send(
        new SendMessageCommand({
          QueueUrl: this.queueUrl,
          MessageBody: body,
          MessageGroupId: messageGroupId,
          MessageDeduplicationId: jobId,
        }),
        { abortSignal: AbortSignal.timeout(AWS_OPERATION_TIMEOUT_MS) },
      );
      return typeof result.MessageId === 'string' && result.MessageId.length > 0;
    } catch (error) {
      if (!(error instanceof SQSServiceException)) return false;
      const status = error.$metadata.httpStatusCode;
      if (
        ['', 'Unknown', 'UnknownError', String(status)].includes(error.name) ||
        TRANSIENT_ERRORS.has(error.name)
      )
        return false;
      if (status !== undefined && status >= 400 && status < 500 && status !== 408 && status !== 429)
        throw error;
      return false;
    }
  }

  async ping(): Promise<void> {
    await this.client.send(
      new GetQueueAttributesCommand({ QueueUrl: this.queueUrl, AttributeNames: ['QueueArn'] }),
      { abortSignal: AbortSignal.timeout(AWS_OPERATION_TIMEOUT_MS) },
    );
  }
}
