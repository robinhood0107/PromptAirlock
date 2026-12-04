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
UNSUPPORTED_INPUT = "선택한 모델이 이 메시지 형식이나 옵션을 지원하지 않습니다. 지원하는 텍스트 형식과 옵션으로 수정하세요."
PROVIDER_DENIALS = {
    "provider_rate_limited": "모델 제공자의 요청 한도에 도달했습니다. 다른 모델을 선택해 새 요청을 보낼 수 있습니다.",
    "provider_auth_error": "모델 제공자가 인증 설정 또는 권한을 거부했습니다. 관리자에게 연결 확인을 요청해 주세요.",
}
MODEL_ID = re.compile(r"[a-z0-9][a-z0-9_.-]{0,79}", re.ASCII)
GATEWAY_ORIGIN = re.compile(r"https://127\.0\.0\.1:[1-9][0-9]{0,4}", re.ASCII)


def model_routes(filename):
    with open(filename, "rb") as file:
        raw = file.read(32769)
    if len(raw) > 32768:
        raise ValueError("invalid_model_routes")
    doc = json.loads(raw)
    if not isinstance(doc, dict) or set(doc) != {"models"} or not isinstance(doc["models"], list):
        raise ValueError("invalid_model_routes")
    routes = {}
    origins = set()
    for row in doc["models"]:
        if not isinstance(row, dict) or set(row) != {"id", "label", "origin"}:
            raise ValueError("invalid_model_routes")
        key, label, origin = row["id"], row["label"], row["origin"]
        if (not isinstance(key, str) or not MODEL_ID.fullmatch(key) or key in routes
                or not isinstance(label, str) or not 1 <= len(label) <= 80
                or any(ord(char) < 32 or ord(char) == 127 for char in label)
                or not isinstance(origin, str) or not GATEWAY_ORIGIN.fullmatch(origin)
                or urlsplit(origin).port is None or origin in origins):
            raise ValueError("invalid_model_routes")
        routes[key] = (label, origin)
        origins.add(origin)
    return routes


def classify(status, data, origin):
    error = data.get("error")
    notice = data.get("prompt_airlock")
    code = error.get("code") if isinstance(error, dict) else None
    if status == 400 and "prompt_airlock" not in data and code == "provider_input_unsupported":
        return "unsupported_input", UNSUPPORTED_INPUT
    if status == 502 and "prompt_airlock" not in data and isinstance(code, str) and code in PROVIDER_DENIALS:
        return code, PROVIDER_DENIALS[code]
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


def encode_chat(body, files, metadata, model="prompt-airlock"):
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
        {"model": model, "messages": selected, "stream": False},
        ensure_ascii=False, separators=(",", ":"),
    ).encode()
    return raw if len(raw) <= REQUEST_LIMIT else None


class Pipe:
    def __init__(self):
        self.busy = False
        self.paused_until = {}
        self.routes_file = os.getenv("PROMPT_AIRLOCK_MODEL_ROUTES_FILE")
        if self.routes_file is not None:
            self.pipes = self._list_models

    def _list_models(self):
        try:
            return [{"id": key, "name": label} for key, (label, _) in model_routes(self.routes_file).items()]
        except (OSError, ValueError):
            return []

    def _model_origin(self, model):
        if self.routes_file is None:
            return os.environ["PROMPT_AIRLOCK_PIPE_ORIGIN"]
        return model_routes(self.routes_file)[model][1]

    def _config(self, model="prompt-airlock"):
        origin = self._model_origin(model)
        if not GATEWAY_ORIGIN.fullmatch(origin):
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
        model = "prompt-airlock"
        try:
            if self.routes_file is not None:
                selected = body.get("model")
                if not isinstance(selected, str) or "." not in selected:
                    return UNAVAILABLE
                model = selected.partition(".")[2]
                if model not in model_routes(self.routes_file):
                    return UNAVAILABLE
            config = self._config(model)
            owner = config[4]
            if owner != (__user__ or {}).get("id") or metadata.get("user_id") != owner:
                return UNAVAILABLE
            raw = encode_chat(body, __files__, metadata, model)
            if raw is None:
                return TEXT_ONLY
            if not await self._authorized(__request__, owner, session, chat):
                return UNAVAILABLE
        except Exception:
            return FAILED
        if self.busy or time.monotonic() < self.paused_until.get(config[0], 0):
            return BUSY
        self.paused_until.pop(config[0], None)

        self.busy = True
        deadline = time.monotonic() + LIFETIME

        async def post(path, payload):
            if self.routes_file is not None and self._model_origin(model) != config[0]:
                raise ValueError("model_route_changed")
            return await asyncio.to_thread(self._post, config, path, payload)

        try:
            status, data = await post(CHAT, raw)
            state, value = classify(status, data, config[0])
            if state == "unsupported_input":
                return value
            if state != "confirm":
                return value if state == "complete" or state in PROVIDER_DENIALS else BLOCKED if state == "blocked" else FAILED
            received = time.monotonic()
            if received >= deadline or not await self._authorized(__request__, owner, session, chat):
                return CANCELLED
            # 기존 소켓이 끊어지면 다른 탭에서 이 요청을 이어 받지 못하게 한다.
            try:
                async with asyncio.timeout_at(asyncio.get_running_loop().time() + max(0, deadline - time.monotonic())):
                    answer = await __event_call__({"type": "confirmation", "data": {
                        "title": "전송 확인",
                        "message": "이 요청을 보내려면 승인이 필요합니다. 요청에 포함된 이전 대화도 함께 검사합니다. "
                                   "편집한 뒤에도 이전 대화에 확인할 내용이 남아 있으면 새 승인이 필요합니다. "
                                   "수정하려면 취소한 뒤 메시지를 편집하세요.",
                        "session_id": session,
                    }})
            except TimeoutError:
                return CANCELLED
            if answer is not True or not await self._authorized(__request__, owner, session, chat) or time.monotonic() >= deadline:
                return CANCELLED

            self.paused_until[config[0]] = received + LIFETIME
            approval = json.dumps({"token": value}, separators=(",", ":")).encode()
            status, data = await post(APPROVE, approval)
            if status != 200 or data.get("approved") is not True:
                return FAILED
            if not await self._authorized(__request__, owner, session, chat) or time.monotonic() >= deadline:
                return CANCELLED
            status, data = await post(CHAT, raw)
            state, value = classify(status, data, config[0])
            if state == "unsupported_input":
                return value
            if state == "complete" or state in PROVIDER_DENIALS:
                # 명시적 제공자 거절은 게이트웨이가 승인 표지를 소모한 뒤에만 반환한다.
                self.paused_until.pop(config[0], None)
                return value
            return BLOCKED if state == "blocked" else FAILED
        except Exception:
            return FAILED
        finally:
            self.busy = False
