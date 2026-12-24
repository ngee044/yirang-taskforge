import { ArgumentMetadata, BadRequestException, Injectable, ValidationPipe } from '@nestjs/common';
import { types } from 'node:util';

// ValidationPipe는 본문을 재귀로 순회하므로 깊게 중첩된 JSON에서 호출 스택이 넘친다.
// 요청 본문의 오류이므로 계약 A-1의 400으로 응답한다
@Injectable()
export class BodyValidationPipe extends ValidationPipe {
  override async transform(value: unknown, metadata: ArgumentMetadata): Promise<unknown> {
    try {
      return (await super.transform(value, metadata)) as unknown;
    } catch (error) {
      if (types.isNativeError(error) && error.name === 'RangeError') {
        throw new BadRequestException('request body is nested too deeply');
      }
      throw error;
    }
  }
}
