"""요청/응답 DTO (Pydantic v2). 계약 필드명은 docs/API.md의 snake_case를 그대로 따른다."""

from __future__ import annotations

from typing import Annotated, Literal

from pydantic import BaseModel, Field, ValidationInfo, field_validator

NulFreeString = Annotated[str, Field(pattern=r"^[^\x00]*$")]


class InputFile(BaseModel):
    filename: NulFreeString = Field(min_length=1, max_length=255)

    @field_validator("filename")
    @classmethod
    def reject_path_traversal(cls, value: str) -> str:
        if value == "." or "/" in value or "\\" in value or ".." in value:
            raise ValueError("invalid input filename")
        return value


class CreateJobRequest(BaseModel):
    task_name: NulFreeString = Field(min_length=1, max_length=128)
    arguments: list[NulFreeString] = Field(default_factory=list, max_length=64)
    input_files: list[InputFile] = Field(default_factory=list, max_length=32)
    timeout_sec: int | None = Field(default=None, strict=True, ge=1, le=3600)

    @field_validator("timeout_sec", mode="before")
    @classmethod
    def integer_value(cls, value: object) -> object:
        if isinstance(value, float) and value.is_integer():
            return int(value)
        return value

    @field_validator("input_files")
    @classmethod
    def validate_filenames(cls, files: list[InputFile], info: ValidationInfo) -> list[InputFile]:
        suffix = {"wordcount": ".wordcount.txt", "checksum": ".sha256.txt"}.get(info.data.get("task_name"), "")
        if any(len(file.filename.encode()) + len(suffix) > 255 for file in files):
            raise ValueError("input or output filename exceeds 255 bytes")
        if len({file.filename for file in files}) != len(files):
            raise ValueError("input filenames must be unique")
        return files


class UploadURL(BaseModel):
    filename: str
    upload_url: str
    method: str = "PUT"


class CreateJobResponse(BaseModel):
    job_id: str
    upload_urls: list[UploadURL]


class ErrorDetail(BaseModel):
    code: str
    message: str


class ErrorResponse(BaseModel):
    success: Literal[False]
    error: ErrorDetail
