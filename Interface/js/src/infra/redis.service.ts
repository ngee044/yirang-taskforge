import { Injectable, Logger, OnApplicationShutdown } from '@nestjs/common';
import { ConfigService } from '@nestjs/config';
import Redis from 'ioredis';

import { AppConfig } from '../config/configuration';
import { REDIS_COMMAND_TIMEOUT_MS } from './timeouts';

export interface Admission {
  jobId: string;
  status: string;
  pending: string;
  ttl: number;
  dueMs: number;
  requestKey: string;
  replay: string;
}

const RESERVE = `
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
return ''`;
const FINISH = `
if redis.call('GET', KEYS[2]) ~= ARGV[1] then return 0 end
if ARGV[3] ~= '' then
    if redis.call('GET', KEYS[1]) ~= ARGV[2] then return 0 end
    redis.call('SET', KEYS[1], ARGV[3], 'KEEPTTL')
    if KEYS[4] and redis.call('GET', KEYS[4]) == ARGV[4] then redis.call('DEL', KEYS[4]) end
end
redis.call('DEL', KEYS[2])
redis.call('ZREM', KEYS[3], KEYS[1])
return 1`;

function keys(job: Admission): string[] {
  const names = [job.jobId, `taskforge:pending:${job.jobId}`, 'taskforge:dispatch'];
  if (job.requestKey) names.push(job.requestKey);
  return names;
}

// Redis 상태 조회/기록 어댑터.
@Injectable()
export class RedisService implements OnApplicationShutdown {
  private readonly client: Redis;
  private readonly logger = new Logger(RedisService.name);

  constructor(config: ConfigService<AppConfig, true>) {
    const password = config.get('redisPassword', { infer: true });
    this.client = new Redis({
      host: config.get('redisHost', { infer: true }),
      port: config.get('redisPort', { infer: true }),
      db: config.get('redisDb', { infer: true }),
      ...(password ? { password } : {}),
      connectTimeout: 2000,
      // connectTimeout은 TCP 수립에만 적용된다. 연결은 되지만 응답하지 않는 서버에는
      // commandTimeout이 없으면 명령이 무기한 대기한다
      commandTimeout: REDIS_COMMAND_TIMEOUT_MS,
      maxRetriesPerRequest: 2,
      lazyConnect: true,
    });
    // error 리스너가 없으면 ioredis가 재연결 실패마다 console.error로 스택을 출력해 구조적 로그를 우회한다
    this.client.on('error', (error: Error) => this.logger.warn(`redis error: ${error.message}`));
  }

  async get(key: string): Promise<string | null> {
    return this.client.get(key);
  }

  async reserve(job: Admission): Promise<string> {
    const names = keys(job);
    const prior = await this.client.eval(
      RESERVE,
      names.length,
      ...names,
      job.status,
      job.ttl,
      job.pending,
      job.dueMs,
      job.replay,
    );
    if (typeof prior !== 'string') throw new Error('invalid reservation result');
    return prior;
  }

  async finish(job: Admission, failure: string): Promise<boolean> {
    const names = keys(job);
    const applied = await this.client.eval(
      FINISH,
      names.length,
      ...names,
      job.pending,
      job.status,
      failure,
      job.replay,
    );
    return applied === 1;
  }

  async ping(): Promise<void> {
    await this.client.ping();
  }

  // Nest가 HTTP 연결을 닫고 진행 중 요청을 마친 뒤 Redis를 정리합니다.
  async onApplicationShutdown(): Promise<void> {
    await this.client.quit();
  }
}
