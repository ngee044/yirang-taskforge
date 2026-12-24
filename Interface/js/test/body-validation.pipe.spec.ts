import 'reflect-metadata';

import { ArgumentMetadata, BadRequestException } from '@nestjs/common';

import { BodyValidationPipe } from '../src/common/body-validation.pipe';
import { CreateJobDto } from '../src/jobs/dto/create-job.dto';

describe('BodyValidationPipe', () => {
  const pipe = new BodyValidationPipe({
    whitelist: true,
    forbidNonWhitelisted: true,
    transform: true,
  });
  const metadata: ArgumentMetadata = { type: 'body', metatype: CreateJobDto };

  it('rejects a body nested deeper than the call stack as a client error', async () => {
    // 계약 A-1의 본문 한도 65,536바이트 안에서 만들 수 있는 깊이입니다.
    const depth = 30000;
    const body = JSON.parse(
      `{"task_name":"wordcount","arguments":${'['.repeat(depth)}${']'.repeat(depth)}}`,
    ) as unknown;

    await expect(pipe.transform(body, metadata)).rejects.toBeInstanceOf(BadRequestException);
  });

  it('keeps the validation of ordinary bodies', async () => {
    const body = { task_name: 'wordcount', input_files: [{ filename: 'a.txt' }] };
    await expect(pipe.transform(body, metadata)).resolves.toBeInstanceOf(CreateJobDto);
    await expect(pipe.transform({ unknown: 1 }, metadata)).rejects.toBeInstanceOf(
      BadRequestException,
    );
  });
});
