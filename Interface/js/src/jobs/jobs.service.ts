import { Inject, Injectable, Logger } from '@nestjs/common';
import { ConfigService } from '@nestjs/config';
import { v4 as uuidv4, validate as validUuid, version as uuidVersion } from 'uuid';

import {
  CatalogNotFoundError,
  EnqueueError,
  IdempotencyConflict,
  JobNotFoundError,
} from '../common/domain-errors';
import { AppConfig } from '../config/configuration';
import { Admission, RedisService } from '../infra/redis.service';
import { S3Service } from '../infra/s3.service';
import { SqsService } from '../infra/sqs.service';
import { CreateJobDto } from './dto/create-job.dto';

const PUBLICATION_WINDOW_SEC = 120;

export interface UploadUrl {
  filename: string;
  upload_url: string;
  method: 'PUT';
}

export interface CreateJobResult {
  job_id: string;
  upload_urls: UploadUrl[];
}

// 계약 #1: SQS 요청 메시지 (docs/API.md)
interface QueueMessage {
  job_id: string;
  mode: 'execute';
  task: {
    name: string;
    arguments: string[];
    timeout_sec?: number;
  };
  download_s3: Array<{ bucket: string; key: string; method: 'GET' }>;
  output_prefix: string;
  enqueued_at: string;
}

@Injectable()
export class JobsService {
  private readonly logger = new Logger(JobsService.name);
  private readonly statusTtlSec: number;
  private readonly presignTtlSec: number;
  private readonly messageGroupId: string;

  constructor(
    @Inject(S3Service) private readonly s3: Pick<S3Service, 'bucket' | 'presignPut'>,
    @Inject(SqsService) private readonly sqs: Pick<SqsService, 'enqueue'>,
    @Inject(RedisService) private readonly redis: Pick<RedisService, 'get' | 'reserve' | 'finish'>,
    config: ConfigService<AppConfig, true>,
  ) {
    this.presignTtlSec = config.get('s3PresignTtlSec', { infer: true });
    this.statusTtlSec = config.get('redisTtlSec', { infer: true });
    this.messageGroupId = config.get('sqsMessageGroupId', { infer: true });
  }

  async createJob(dto: CreateJobDto, requestKey = ''): Promise<CreateJobResult> {
    const jobId = uuidv4();
    const started = Date.now();
    const seconds = Math.floor(started / 1000);
    const now = utcNow();

    const inputFiles = dto.input_files ?? [];
    const identity = {
      task_name: dto.task_name,
      arguments: dto.arguments ?? [],
      filenames: inputFiles.map((file) => file.filename),
      timeout_sec: dto.timeout_sec ?? 0,
    };
    const previousJob = (raw: string): CreateJobResult => {
      const previous = JSON.parse(raw) as typeof identity & { result?: CreateJobResult };
      if (
        previous.task_name !== identity.task_name ||
        previous.timeout_sec !== identity.timeout_sec ||
        JSON.stringify(previous.arguments) !== JSON.stringify(identity.arguments) ||
        JSON.stringify(previous.filenames) !== JSON.stringify(identity.filenames)
      )
        throw new IdempotencyConflict();
      const result = previous.result;
      if (
        !result ||
        typeof result.job_id !== 'string' ||
        !validUuid(result.job_id) ||
        uuidVersion(result.job_id) !== 4 ||
        result.job_id !== result.job_id.toLowerCase() ||
        !Array.isArray(result.upload_urls) ||
        result.upload_urls.length !== inputFiles.length ||
        result.upload_urls.some(
          (item, i) =>
            item?.filename !== inputFiles[i].filename ||
            item.method !== 'PUT' ||
            typeof item.upload_url !== 'string' ||
            !item.upload_url,
        )
      ) {
        throw new EnqueueError('invalid stored response');
      }
      return result;
    };
    if (requestKey) {
      requestKey = `taskforge:request:${requestKey}`;
      if (inputFiles.length) {
        const existing = await this.redis.get(requestKey);
        if (existing) return previousJob(existing);
      }
    }
    const uploadUrls: UploadUrl[] = [];
    const downloads: QueueMessage['download_s3'] = [];
    for (const inputFile of inputFiles) {
      const key = `jobs/${jobId}/inputs/${inputFile.filename}`;
      const url = await this.s3.presignPut(key);
      uploadUrls.push({ filename: inputFile.filename, upload_url: url, method: 'PUT' });
      downloads.push({ bucket: this.s3.bucket, key, method: 'GET' });
    }

    // 계약 #2: queued 상태를 SQS 발행 이전에 기록해 워커의 running 갱신을 덮어쓰지 않게 한다
    const status = {
      job_id: jobId,
      task_name: dto.task_name,
      status: 'queued',
      enqueued_at: now,
      updated_at: now,
    };

    const message: QueueMessage = {
      job_id: jobId,
      mode: 'execute',
      task: {
        name: dto.task_name,
        arguments: dto.arguments ?? [],
        // @IsOptional은 null도 통과시킨다. null을 실으면 워커가 계약 B 스키마 위반으로 failed 처리한다
        ...(dto.timeout_sec != null ? { timeout_sec: dto.timeout_sec } : {}),
      },
      download_s3: downloads,
      output_prefix: `jobs/${jobId}/outputs/`,
      enqueued_at: now,
    };

    const result = { job_id: jobId, upload_urls: uploadUrls };
    // SQS는 본문에 U+FFFE·U+FFFF를 허용하지 않으므로 JSON 이스케이프로 전달한다
    const body = JSON.stringify(message)
      .replaceAll('\ufffe', '\\ufffe')
      .replaceAll('\uffff', '\\uffff');
    const minTtl = PUBLICATION_WINDOW_SEC + 60 + (downloads.length ? this.presignTtlSec : 0);
    const job: Admission = {
      jobId,
      status: JSON.stringify(status),
      pending: JSON.stringify({
        body,
        group_id: this.messageGroupId,
        upload_until: downloads.length ? seconds + this.presignTtlSec : 0,
        publish_until: downloads.length ? 0 : seconds + PUBLICATION_WINDOW_SEC,
      }),
      ttl: this.statusTtlSec ? Math.max(this.statusTtlSec, minTtl) : 0,
      dueMs: started + (downloads.length ? 0 : 20000),
      requestKey,
      replay: requestKey ? JSON.stringify({ ...identity, result }) : '',
    };
    const prior = await this.redis.reserve(job);
    if (prior) return previousJob(prior);

    if (!downloads.length) {
      let confirmed: boolean;
      try {
        confirmed = await this.sqs.enqueue(body, this.messageGroupId, jobId);
      } catch {
        const applied = await this.finish(
          job,
          JSON.stringify({
            ...status,
            status: 'failed',
            failure_reason: 'queue rejected request',
            updated_at: utcNow(),
          }),
        );
        if (applied) throw new EnqueueError('queue rejected request');
        return result;
      }
      if (confirmed) await this.finish(job, '');
      else this.logger.warn(`queue delivery unconfirmed [job_id=${jobId}]`);
    }
    this.logger.log(`job accepted: ${jobId} inputs=${inputFiles.length}`);
    return result;
  }

  private async finish(job: Admission, failure: string): Promise<boolean> {
    try {
      return await this.redis.finish(job, failure);
    } catch {
      this.logger.warn(`dispatch confirmation deferred [job_id=${job.jobId}]`);
      return false;
    }
  }

  async getJob(jobId: string): Promise<unknown> {
    // 상태 문서의 Redis 키가 job_id이므로 형식을 검증하지 않으면 task_catalog 등
    // 임의 키를 job 문서로 조회할 수 있다 (계약 A-2)
    if (!isJobId(jobId)) {
      throw new JobNotFoundError(jobId);
    }

    const value = await this.redis.get(jobId);
    if (value === null) {
      throw new JobNotFoundError(jobId);
    }
    return JSON.parse(value) as unknown;
  }

  async getTaskCatalog(): Promise<unknown> {
    const value = await this.redis.get('task_catalog');
    if (value === null) {
      throw new CatalogNotFoundError();
    }
    return JSON.parse(value) as unknown;
  }
}

// 계약 A-1이 규정한 UUID 형식. 문자 클래스 검증으로는 task_catalog 같은 비-job 키가
// 통과하므로(같은 Redis 키스페이스를 공유) UUID 형식을 요구한다
const JOB_ID_PATTERN = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i;

function isJobId(value: string): boolean {
  return JOB_ID_PATTERN.test(value);
}

function utcNow(): string {
  return new Date().toISOString().replace(/\.\d{3}Z$/, 'Z');
}
