import { ArgumentsHost, Catch, ExceptionFilter, HttpException, Logger } from '@nestjs/common';
import { Response } from 'express';

import { errorEnvelope } from './envelope';
import {
  CatalogNotFoundError,
  DomainError,
  IdempotencyConflict,
  JobNotFoundError,
} from './domain-errors';

// 도메인/인프라 예외 → HTTP envelope 변환 경계.
// 스택 트레이스 등 내부 정보는 응답에 노출하지 않는다.
@Catch()
export class DomainExceptionFilter implements ExceptionFilter {
  private readonly logger = new Logger(DomainExceptionFilter.name);

  catch(exception: unknown, host: ArgumentsHost): void {
    const response = host.switchToHttp().getResponse<Response>();

    if (exception instanceof JobNotFoundError || exception instanceof CatalogNotFoundError) {
      response.status(404).json(errorEnvelope(exception.code, exception.message));
      return;
    }

    if (exception instanceof IdempotencyConflict) {
      response.status(409).json(errorEnvelope(exception.code, exception.message));
      return;
    }

    if (exception instanceof DomainError) {
      this.logger.error(`domain error: ${exception.code} ${exception.message}`);
      response.status(500).json(errorEnvelope(exception.code, 'internal error'));
      return;
    }

    if (exception instanceof HttpException) {
      const status = exception.getStatus();
      const body = exception.getResponse();
      const message =
        typeof body === 'object' && body !== null && 'message' in body
          ? String(body.message)
          : exception.message;
      const code = status === 400 ? 'invalid_request' : status === 404 ? 'not_found' : 'http_error';
      response.status(status).json(errorEnvelope(code, message));
      return;
    }

    if (isClientHttpError(exception) && exception.status === 413) {
      response.status(413).json(errorEnvelope('request_too_large', 'request exceeds 65536 bytes'));
      return;
    }

    // body-parser 오류(415 charset 등)는 HttpException이 아니라 catch-all로 떨어진다.
    // Nest가 400으로 바꿔 주는 JSON 문법 오류와 같은 요청 본문 오류이므로 계약 A-1의 400으로 응답한다
    if (isClientHttpError(exception)) {
      this.logger.warn(`request body rejected with status ${exception.status}`);
      response.status(400).json(errorEnvelope('invalid_request', 'request body is invalid'));
      return;
    }

    this.logger.error(`unhandled error: ${String(exception)}`);
    response.status(500).json(errorEnvelope('internal_error', 'internal error'));
  }
}

function isClientHttpError(exception: unknown): exception is { status: number } {
  if (typeof exception !== 'object' || exception === null || !('status' in exception)) {
    return false;
  }

  const status = exception.status;
  return typeof status === 'number' && status >= 400 && status < 500;
}
