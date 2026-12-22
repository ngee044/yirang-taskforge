"""요청/응답 DTO (Pydantic v2). 계약 필드명은 docs/API.md의 snake_case를 그대로 따른다."""

from __future__ import annotations

from typing import Annotated

from pydantic import BaseModel, Field, field_validator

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
    arguments: list[NulFreeString] = Field(default_factory=list)
    input_files: list[InputFile] = Field(default_factory=list)
    timeout_sec: int | None = Field(default=None, strict=True, ge=1, le=3600)

    @field_validator("input_files")
    @classmethod
    def unique_filenames(cls, files: list[InputFile]) -> list[InputFile]:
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
