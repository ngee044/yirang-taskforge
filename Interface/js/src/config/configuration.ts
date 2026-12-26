// 환경변수 기반 설정 (12-factor). env 키는 Go/Python 인터페이스와 동일하다.
export interface AppConfig {
  httpPort: number;
  awsRegion: string;
  awsEndpointUrl: string;
  s3Bucket: string;
  s3PresignTtlSec: number;
  sqsRequestQueueUrl: string;
  sqsMessageGroupId: string;
  redisHost: string;
  redisPort: number;
  redisDb: number;
  redisPassword: string;
  redisTtlSec: number;
}

export function loadConfiguration(): AppConfig {
  return {
    httpPort: parseIntEnv('HTTP_PORT', 8082),
    awsRegion: process.env.AWS_REGION ?? 'us-east-1',
    awsEndpointUrl: process.env.AWS_ENDPOINT_URL ?? '',
    s3Bucket: process.env.S3_BUCKET ?? 'taskforge-jobs',
    s3PresignTtlSec: parseIntEnv('S3_PRESIGN_TTL_SEC', 600),
    sqsRequestQueueUrl: process.env.SQS_REQUEST_QUEUE_URL ?? '',
    // 빈 그룹 ID로는 기동해도 발행이 모두 실패하므로 기본값을 쓴다
    sqsMessageGroupId: process.env.SQS_MESSAGE_GROUP_ID || 'request',
    redisHost: process.env.REDIS_HOST ?? '127.0.0.1',
    redisPort: parseIntEnv('REDIS_PORT', 6379),
    redisDb: parseIntEnv('REDIS_DB', 0),
    redisPassword: process.env.REDIS_PASSWORD ?? '',
    redisTtlSec: parseIntEnv('REDIS_TTL_SEC', 3600),
  };
}

// 필수값이 없으면 부트 시점에 즉시 실패한다 (fail-fast)
export function validateRequired(config: AppConfig): void {
  if (!config.sqsRequestQueueUrl) {
    throw new Error('SQS_REQUEST_QUEUE_URL is required');
  }
  if (config.s3PresignTtlSec < 1 || config.s3PresignTtlSec > 604800) {
    throw new Error('S3_PRESIGN_TTL_SEC must be 1..604800');
  }
  if (config.redisTtlSec < 0) throw new Error('REDIS_TTL_SEC must be non-negative');
  if (config.redisDb < 0) throw new Error('REDIS_DB must be non-negative');
  if (!config.s3Bucket) {
    throw new Error('S3_BUCKET is required');
  }
}

function parseIntEnv(key: string, fallback: number): number {
  const raw = process.env[key];
  if (raw === undefined || raw === '') {
    return fallback;
  }
  const parsed = Number(raw);
  if (!Number.isSafeInteger(parsed)) {
    throw new Error(`invalid integer for ${key}: ${raw}`);
  }
  return parsed;
}
