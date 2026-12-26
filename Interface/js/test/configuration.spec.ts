import { loadConfiguration, validateRequired } from '../src/config/configuration';

describe('configuration', () => {
  const env = process.env;
  beforeEach(() => {
    process.env = { SQS_REQUEST_QUEUE_URL: 'http://localhost/queue.fifo' };
  });
  afterAll(() => {
    process.env = env;
  });

  it('uses the default group for an empty SQS_MESSAGE_GROUP_ID', () => {
    process.env.SQS_MESSAGE_GROUP_ID = '';
    expect(loadConfiguration().sqsMessageGroupId).toBe('request');
  });

  it('rejects a negative REDIS_DB', () => {
    process.env.REDIS_DB = '-1';
    expect(() => validateRequired(loadConfiguration())).toThrow('REDIS_DB');
    process.env.REDIS_DB = '15';
    expect(() => validateRequired(loadConfiguration())).not.toThrow();
  });
});
