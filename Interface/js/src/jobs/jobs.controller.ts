import {
  BadRequestException,
  Body,
  Controller,
  Get,
  Headers,
  HttpCode,
  Param,
  Post,
  Req,
  type RawBodyRequest,
} from '@nestjs/common';
import type { Request } from 'express';
import { isUtf8 } from 'node:buffer';

import { Envelope, successEnvelope } from '../common/envelope';
import { CreateJobDto } from './dto/create-job.dto';
import { CreateJobResult, JobsService } from './jobs.service';

// 컨트롤러는 얇게: DTO 검증 → 서비스 호출 → envelope 매핑만 수행한다.
@Controller('api/v1')
export class JobsController {
  constructor(private readonly jobs: JobsService) {}

  @Post('jobs')
  @HttpCode(202)
  async create(
    @Body() dto: CreateJobDto,
    @Req() request: RawBodyRequest<Request>,
    @Headers('idempotency-key') requestKey?: string,
  ): Promise<Envelope<CreateJobResult>> {
    // UTF-16으로 인코딩한 ASCII JSON은 NUL을 포함해도 isUtf8을 통과합니다.
    if (!request.rawBody || !isUtf8(request.rawBody) || request.rawBody.includes(0))
      throw new BadRequestException('request must be valid UTF-8');
    const suffix =
      dto.task_name === 'wordcount'
        ? '.wordcount.txt'
        : dto.task_name === 'checksum'
          ? '.sha256.txt'
          : '';
    if (
      dto.input_files?.some(({ filename }) => Buffer.byteLength(filename) + suffix.length > 255)
    ) {
      throw new BadRequestException('input or output filename exceeds 255 bytes');
    }
    if (
      requestKey !== undefined &&
      !/^[a-f0-9]{8}-[a-f0-9]{4}-4[a-f0-9]{3}-[89ab][a-f0-9]{3}-[a-f0-9]{12}$/i.test(requestKey)
    ) {
      throw new BadRequestException('Idempotency-Key must be a UUID v4');
    }
    const result = await this.jobs.createJob(dto, requestKey?.toLowerCase());
    return successEnvelope(result);
  }

  @Get('jobs/:job_id')
  async get(@Param('job_id') jobId: string): Promise<Envelope<unknown>> {
    const document = await this.jobs.getJob(jobId);
    return successEnvelope(document);
  }

  @Get('tasks')
  async tasks(): Promise<Envelope<unknown>> {
    const catalog = await this.jobs.getTaskCatalog();
    return successEnvelope(catalog);
  }
}
