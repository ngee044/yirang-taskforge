import { once } from 'node:events';
import { AddressInfo, createServer, Socket } from 'node:net';
import { setTimeout as delay } from 'node:timers/promises';

import { ConfigService } from '@nestjs/config';

import { AppConfig } from '../src/config/configuration';
import { RedisService } from '../src/infra/redis.service';

describe('Redis connection', () => {
  const job = {
    jobId: 'job',
    status: 'queued',
    pending: 'body',
    dueMs: 0,
    ttl: 60,
    requestKey: '',
    replay: '',
  };
  const received: string[] = [];
  const sockets: Socket[] = [];
  // 받은 명령마다 응답을 정한다. 빈 문자열이면 응답하지 않는다
  let reply: (command: string, socket: Socket) => string;
  let redis: RedisService;

  const reservations = (): string[] =>
    received.filter((command) => command.includes('\r\neval\r\n'));
  const connect = (redisDb: number): RedisService =>
    new RedisService(
      new ConfigService<AppConfig, true>({
        redisHost: '127.0.0.1',
        redisPort: (server.address() as AddressInfo).port,
        redisDb,
        redisPassword: '',
      }),
    );

  const server = createServer((socket) => {
    sockets.push(socket);
    socket.on('data', (data) => {
      for (const command of data.toString().split(/(?=\*\d+\r\n\$)/)) {
        received.push(command);
        socket.write(reply(command, socket));
      }
    });
  });

  beforeAll(() => new Promise<void>((resolve) => server.listen(0, '127.0.0.1', resolve)));
  beforeEach(() => {
    received.length = sockets.length = 0;
    reply = () => '+OK\r\n';
    redis = connect(0);
  });
  // 단언이 실패해도 재연결을 멈춰 Jest가 끝나게 한다
  afterEach(async () => {
    await redis.onApplicationShutdown().catch(() => undefined);
    sockets.forEach((socket) => socket.destroy());
  });
  afterAll(() => server.close());

  it.each([
    'ERR DB index is out of range',
    "NOPERM User default has no permissions to run the 'select' command",
  ])(
    'never uses database 0 when SELECT fails: %s',
    async (failure) => {
      redis = connect(99);
      reply = (command) => (command.includes('\r\nselect\r\n') ? `-${failure}\r\n` : '+OK\r\n');
      await expect(redis.get('job')).rejects.toThrow();
      expect(received.filter((command) => command.includes('\r\nselect\r\n'))).not.toHaveLength(0);
      expect(received.filter((command) => command.includes('\r\nget\r\n'))).toHaveLength(0);
      reply = () => '+OK\r\n';
      await expect(redis.get('job')).resolves.toBe('OK');
    },
    15000,
  );

  it('replaces a silent connection and never replays the command it reported as failed', async () => {
    await expect(redis.get('before')).resolves.toBe('OK');
    reply = (_, socket) => (socket === sockets[0] ? '' : '+OK\r\n');
    await expect(redis.reserve(job)).rejects.toThrow();
    await expect(redis.get('after')).resolves.toBe('OK');
    expect(reservations()).toHaveLength(1);
  }, 15000);

  it('resends a pending command after the server closes the connection and keeps the next one', async () => {
    await expect(redis.get('before')).resolves.toBe('OK');
    reply = (_, socket) => {
      if (socket === sockets[0]) socket.destroy();
      return '+OK\r\n';
    };
    await expect(redis.get('pending')).resolves.toBe('OK');
    // 닫힌 연결에서 시작한 제한 시간이 지나도 새 연결은 유지되어야 한다
    await delay(2500);
    await expect(redis.get('after')).resolves.toBe('OK');
    expect(sockets.length).toBe(2);
  }, 15000);

  it('never runs a reservation that timed out while Redis was loading', async () => {
    let loading = true;
    reply = (command) =>
      loading && command.includes('\r\ninfo\r\n') ? '$9\r\nloading:1\r\n' : '+OK\r\n';
    await expect(redis.reserve(job)).rejects.toThrow('Command timed out');
    loading = false;
    await expect(redis.get('after')).resolves.toBe('OK');
    expect(reservations()).toHaveLength(0);
  }, 15000);

  it('never runs a reservation that timed out after arriving on a closing connection', async () => {
    await expect(redis.get('before')).resolves.toBe('OK');
    let loading = true;
    reply = (command) =>
      loading && command.includes('\r\ninfo\r\n') ? '$9\r\nloading:1\r\n' : '+OK\r\n';
    const ended = once(redis['client'].stream, 'end');
    sockets[0].end();
    await ended;
    // 소켓에는 더 쓸 수 없지만 ioredis의 상태는 아직 ready인 순간
    expect(redis['client'].status).toBe('ready');
    await expect(redis.reserve(job)).rejects.toThrow('Command timed out');
    loading = false;
    await expect(redis.get('after')).resolves.toBe('OK');
    expect(reservations()).toHaveLength(0);
  }, 15000);
});
