"""
title: Prompt Airlock 확인
version: 0.1.0
required_open_webui_version: 0.13.5
"""

import asyncio
import http.client
import json
import os
import re
import ssl
import time
from pathlib import Path
from urllib.parse import urlsplit


CHAT = "/v1/chat/completions"
APPROVE = "/v1/confirmations/approve"
REQUEST_LIMIT = 64 * 1024
RESPONSE_LIMIT = 2 * 1024 * 1024
LIFETIME = 300
UNAVAILABLE = "이 세션에서는 전송할 수 없습니다. 새 대화에서 다시 확인해 주세요."
CANCELLED = "확인을 취소했거나 기한이 지났습니다. 수정하려면 기존 메시지를 편집한 뒤 다시 제출하세요."
BLOCKED = "보호 정책에 따라 차단됐습니다. 입력을 수정해 주세요."
FAILED = "게이트웨이의 처리 결과를 확인하지 못했습니다. 자동으로 다시 보내지 않습니다."
BUSY = "이 출처에서 다른 요청을 처리 중이거나 앞선 승인 상태를 확인할 수 없습니다."
TEXT_ONLY = "이 연결은 텍스트 대화만 지원합니다. 첨부 또는 도구가 포함된 요청은 보내지 않았습니다."


def classify(status, data, origin):
    error = data.get("error")
    notice = data.get("prompt_airlock")
    code = error.get("code") if isinstance(error, dict) else None
    decision = notice.get("decision") if isinstance(notice, dict) else None
    if (status == 200 and decision == "blocked") or (status == 400 and code == "entity_blocked") or (
        status == 403 and code in {"grade_classified", "grade_sensitive", "grade_unresolved"}
    ):
        return "blocked", None
    mark = None
    if status == 409 and code == "confirmation_required" and "prompt_airlock" not in data:
        mark = error.get("confirm_token")
    elif status == 200 and decision == "confirmation_required" and "error" not in data:
        link = notice.get("approval_url")
        prefix = f"{origin}/console/confirm?token="
        if isinstance(link, str) and link.startswith(prefix):
            mark = link[len(prefix):]
    elif status == 200 and "prompt_airlock" not in data and "error" not in data:
        choices = data.get("choices")
        if isinstance(choices, list) and len(choices) == 1 and isinstance(choices[0], dict):
            message = choices[0].get("message")
            if isinstance(message, dict) and isinstance(message.get("content"), str):
                return "complete", message["content"]
    if isinstance(mark, str) and re.fullmatch(r"[a-f0-9]{32}", mark):
        return "confirm", mark
    return "error", None


def encode_chat(body, files, metadata):
    if files or any(body.get(key) or metadata.get(key) for key in ("files", "tools", "tool_ids")):
        return None
    messages = body.get("messages")
    if not isinstance(messages, list) or not messages:
        return None
    selected = []
    for message in messages:
        if not isinstance(message, dict) or not isinstance(message.get("role"), str):
            return None
        content = message.get("content")
        if not isinstance(content, str) or "<attached_files>" in content or any(
            message.get(key) for key in ("files", "attachments", "tool_calls", "tool_call_id")
        ):
            return None
        selected.append({"role": message["role"], "content": content})
    if selected[-1]["role"] != "user":
        return None
    raw = json.dumps(
        {"model": "prompt-airlock", "messages": selected, "stream": False},
        ensure_ascii=False, separators=(",", ":"),
    ).encode()
    return raw if len(raw) <= REQUEST_LIMIT else None


class Pipe:
    def __init__(self):
        self.busy = False
        self.paused_until = 0

    def _config(self):
        origin = os.environ["PROMPT_AIRLOCK_PIPE_ORIGIN"]
        if not re.fullmatch(r"https://127\.0\.0\.1:[1-9][0-9]{0,4}", origin):
            raise ValueError("invalid_gateway_origin")
        port = urlsplit(origin).port
        ca = ssl.create_default_context(cafile=os.environ["PROMPT_AIRLOCK_PIPE_CA_FILE"])
        token = Path(os.environ["PROMPT_AIRLOCK_PIPE_TOKEN_FILE"]).read_text(encoding="utf-8").strip()
        user = Path(os.environ["PROMPT_AIRLOCK_PIPE_USER_FILE"]).read_text(encoding="utf-8").strip()
        if not re.fullmatch(r"[A-Za-z0-9_-]{1,256}", token) or not user:
            raise ValueError("invalid_source")
        return origin, port, ca, token, user

    @staticmethod
    def _post(config, path, body):
        _, port, ca, token, _ = config
        connection = http.client.HTTPSConnection("127.0.0.1", port, context=ca, timeout=150)
        try:
            connection.request("POST", path, body=body, headers={
                "Authorization": f"Bearer {token}",
                "X-Prompt-Airlock-Grade": "O",
                "Content-Type": "application/json",
            })
            response = connection.getresponse()
            data = response.read(RESPONSE_LIMIT + 1)
            if len(data) > RESPONSE_LIMIT:
                raise ValueError("response_too_large")
            decoded = json.loads(data)
            if not isinstance(decoded, dict):
                raise ValueError("invalid_response")
            return response.status, decoded
        finally:
            connection.close()

    @staticmethod
    async def _authorized(request, owner, session, chat):
        from open_webui.models.chats import Chats
        from open_webui.socket.main import get_user_id_from_session_pool
        from open_webui.utils.auth import get_optional_verified_user_from_request

        if get_user_id_from_session_pool(session) != owner:
            return False
        user = await get_optional_verified_user_from_request(request)
        if user is None or user.id != owner:
            return False
        owned_chat = await Chats.get_chat_by_id_and_user_id(chat, owner)
        return owned_chat is not None and get_user_id_from_session_pool(session) == owner

    async def pipe(self, body, __user__, __metadata__, __request__, __event_call__, __task__=None, __files__=None):
        if __task__ is not None or not callable(__event_call__):
            return UNAVAILABLE
        metadata = __metadata__ or {}
        session, chat, message = (metadata.get(key) for key in ("session_id", "chat_id", "message_id"))
        if not all(isinstance(value, str) and value for value in (session, chat, message)):
            return UNAVAILABLE
        try:
            config = self._config()
            owner = config[4]
            if owner != (__user__ or {}).get("id") or metadata.get("user_id") != owner:
                return UNAVAILABLE
            raw = encode_chat(body, __files__, metadata)
            if raw is None:
                return TEXT_ONLY
            if not await self._authorized(__request__, owner, session, chat):
                return UNAVAILABLE
        except Exception:
            return FAILED
        if self.busy or time.monotonic() < self.paused_until:
            return BUSY

        self.busy = True
        deadline = time.monotonic() + LIFETIME
        try:
            status, data = await asyncio.to_thread(self._post, config, CHAT, raw)
            state, value = classify(status, data, config[0])
            if state != "confirm":
                return value if state == "complete" else BLOCKED if state == "blocked" else FAILED
            received = time.monotonic()
            if received >= deadline or not await self._authorized(__request__, owner, session, chat):
                return CANCELLED
            # 기존 소켓이 끊어지면 다른 탭에서 이 요청을 이어 받지 못하게 한다.
            try:
                async with asyncio.timeout_at(asyncio.get_running_loop().time() + max(0, deadline - time.monotonic())):
                    answer = await __event_call__({"type": "confirmation", "data": {
                        "title": "전송 확인",
                        "message": "게이트웨이가 보내기 전 확인을 요청했습니다. 수정하려면 취소한 뒤 메시지를 편집하세요.",
                        "session_id": session,
                    }})
            except TimeoutError:
                return CANCELLED
            if answer is not True or not await self._authorized(__request__, owner, session, chat) or time.monotonic() >= deadline:
                return CANCELLED

            self.paused_until = received + LIFETIME
            approval = json.dumps({"token": value}, separators=(",", ":")).encode()
            status, data = await asyncio.to_thread(self._post, config, APPROVE, approval)
            if status != 200 or data.get("approved") is not True:
                return FAILED
            if not await self._authorized(__request__, owner, session, chat) or time.monotonic() >= deadline:
                return CANCELLED
            status, data = await asyncio.to_thread(self._post, config, CHAT, raw)
            state, value = classify(status, data, config[0])
            if state == "complete":
                self.paused_until = 0
                return value
            return BLOCKED if state == "blocked" else FAILED
        except Exception:
            return FAILED
        finally:
            self.busy = False
