import { Type } from 'class-transformer';
import {
  ArrayMaxSize,
  ArrayUnique,
  IsArray,
  IsInt,
  IsObject,
  IsOptional,
  IsString,
  Length,
  Matches,
  Max,
  Min,
  NotContains,
  NotEquals,
  ValidateIf,
  ValidateNested,
} from 'class-validator';

const VALID_UNICODE = /^[^\uD800-\uDFFF]*$/u;

// 계약(docs/API.md)의 snake_case 필드명을 그대로 사용한다.
export class InputFileDto {
  @IsString()
  @Matches(VALID_UNICODE)
  @Length(1, 255)
  @NotEquals('.')
  @NotContains('\0', { message: 'filename must not contain NUL' })
  // s 플래그가 없으면 `.`이 개행 계열 문자(U+000A/000D/2028/2029)에 매칭되지 않아
  // "a\n.." 처럼 개행 뒤에 오는 `..`가 선행 부정 탐색을 통과한다
  @Matches(/^(?!.*\.\.)[^/\\]+$/s, { message: 'filename must not contain path separators' })
  filename!: string;
}

export class CreateJobDto {
  @IsString()
  @Matches(VALID_UNICODE)
  @Matches(/^.{1,128}$/su, { message: 'task_name must contain 1 to 128 code points' })
  @NotContains('\0', { message: 'task_name must not contain NUL' })
  task_name!: string;

  @ValidateIf((_, value: unknown) => value !== undefined)
  @IsArray()
  @IsString({ each: true })
  @Matches(VALID_UNICODE, { each: true })
  @NotContains('\0', { each: true, message: 'arguments must not contain NUL' })
  @ArrayMaxSize(64)
  arguments?: string[];

  @ValidateIf((_, value: unknown) => value !== undefined)
  @IsArray()
  @IsObject({ each: true })
  @ArrayUnique((file: InputFileDto | null) => file?.filename)
  @ValidateNested({ each: true })
  @Type(() => InputFileDto)
  @ArrayMaxSize(32)
  input_files?: InputFileDto[];

  @IsOptional()
  @IsInt()
  @Min(1)
  @Max(3600)
  timeout_sec?: number | null;
}
