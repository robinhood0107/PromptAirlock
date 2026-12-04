import asyncio
import json
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import AsyncMock, MagicMock, patch

import prompt_airlock_pipe as plugin


ORIGIN = "https://127.0.0.1:18743"
MARK = "a" * 32
META = {"session_id": "s", "chat_id": "c", "message_id": "m", "user_id": "owner"}
BODY = {"model": "pipe", "stream": True, "messages": [{"role": "user", "content": "합성 입력"}]}
COMPLETE = (200, {"choices": [{"message": {"content": "합성 답변"}}]})
CONFIRM = (409, {"error": {"code": "confirmation_required", "confirm_token": MARK}})
COMPATIBLE = (200, {"prompt_airlock": {
    "decision": "confirmation_required", "approval_url": f"{ORIGIN}/console/confirm?token={MARK}",
}})
APPROVED = (200, {"approved": True})


class PipeTest(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.pipe = plugin.Pipe()
        self.pipe._config = MagicMock(return_value=(ORIGIN, 18743, None, "synthetic-source", "owner"))
        self.pipe._authorized = AsyncMock(return_value=True)
        self.pipe._post = MagicMock()
        self.event = AsyncMock(return_value=True)

    async def run_pipe(self, **overrides):
        defaults = {"body": BODY, "__user__": {"id": "owner"}, "__metadata__": META,
                    "__request__": object(), "__event_call__": self.event}
        return await self.pipe.pipe(**(defaults | overrides))

    def paths(self):
        return [call.args[1] for call in self.pipe._post.call_args_list]

    async def test_both_confirmation_responses_replay_exact_bytes_once(self):
        for response in (CONFIRM, COMPATIBLE):
            self.pipe._post.reset_mock()
            self.event.reset_mock()
            self.pipe._post.side_effect = [response, APPROVED, COMPLETE]
            self.assertEqual(await self.run_pipe(), "합성 답변")
            self.assertEqual(self.paths(), [plugin.CHAT, plugin.APPROVE, plugin.CHAT])
            first, approval, last = (call.args[2] for call in self.pipe._post.call_args_list)
            self.assertEqual(first, last)
            self.assertEqual(json.loads(first), {"model": "prompt-airlock", "stream": False,
                                                "messages": BODY["messages"]})
            self.assertEqual(json.loads(approval), {"token": MARK})
            self.event.assert_awaited_once()
            event = self.event.await_args.args[0]
            self.assertEqual(event["type"], "confirmation")
            self.assertEqual(event["data"]["session_id"], META["session_id"])
            self.assertIn("이전 대화도 함께 검사", event["data"]["message"])
            self.assertIn("새 승인이 필요", event["data"]["message"])
            for sensitive in (MARK, "synthetic-source", BODY["messages"][0]["content"]):
                self.assertNotIn(sensitive, json.dumps(event, ensure_ascii=False))

    async def test_normal_and_blocked_have_no_event(self):
        self.pipe._post.side_effect = [COMPLETE, (200, {"prompt_airlock": {"decision": "blocked"}}),
                                       (400, {"error": {"code": "entity_blocked"}})]
        self.assertEqual(await self.run_pipe(), "합성 답변")
        self.assertEqual(await self.run_pipe(), plugin.BLOCKED)
        self.assertEqual(await self.run_pipe(), plugin.BLOCKED)
        self.event.assert_not_awaited()
        self.assertEqual(self.paths(), [plugin.CHAT] * 3)

    async def test_unsupported_input_has_no_confirmation_or_route_hold(self):
        self.pipe._post.side_effect = [(400, {"error": {"code": "provider_input_unsupported"}}), COMPLETE]
        self.assertEqual(await self.run_pipe(), plugin.UNSUPPORTED_INPUT)
        self.assertEqual(await self.run_pipe(), "합성 답변")
        self.event.assert_not_awaited()
        self.assertEqual(self.paths(), [plugin.CHAT] * 2)

    async def test_cancel_and_ambiguous_event_never_approve(self):
        self.pipe._post.side_effect = [CONFIRM] * 4
        for answer in (False, None, "true", {"error": "disconnected"}):
            self.event.return_value = answer
            self.assertEqual(await self.run_pipe(), plugin.CANCELLED)
        self.assertEqual(self.paths(), [plugin.CHAT] * 4)

    async def test_session_and_task_checks_before_transport(self):
        self.assertEqual(await self.run_pipe(__task__="title"), plugin.UNAVAILABLE)
        self.assertEqual(await self.run_pipe(__event_call__=None), plugin.UNAVAILABLE)
        self.assertEqual(await self.run_pipe(__user__={"id": "other"}), plugin.UNAVAILABLE)
        self.assertEqual(await self.run_pipe(__metadata__=META | {"user_id": "other"}), plugin.UNAVAILABLE)
        self.assertEqual(await self.run_pipe(__metadata__=META | {"session_id": None}), plugin.UNAVAILABLE)
        self.pipe._authorized.return_value = False
        self.assertEqual(await self.run_pipe(), plugin.UNAVAILABLE)
        self.pipe._post.assert_not_called()

    async def test_files_tools_and_multimodal_fail_closed(self):
        for options in ({"__files__": [{"id": "test"}]}, {"__metadata__": META | {"tool_ids": ["test"]}},
                        {"body": BODY | {"messages": [{"role": "user", "content": []}]}},
                        {"body": BODY | {"messages": [{"role": "user", "content": "<attached_files>"}]}}):
            self.assertEqual(await self.run_pipe(**options), plugin.TEXT_ONLY)
        self.pipe._post.assert_not_called()

    async def test_lost_permission_and_expiry_do_not_replay(self):
        self.pipe._post.side_effect = [CONFIRM, APPROVED]
        self.pipe._authorized.side_effect = [True, True, True, False]
        self.assertEqual(await self.run_pipe(), plugin.CANCELLED)
        self.assertEqual(self.paths(), [plugin.CHAT, plugin.APPROVE])
        self.pipe._authorized.side_effect = None
        self.assertEqual(await self.run_pipe(), plugin.BUSY)

    async def test_expired_after_dialog_no_approval(self):
        self.pipe._post.return_value = CONFIRM
        clock = MagicMock(side_effect=[0, 0, 0, 0, 300])
        with patch.object(plugin, "time", SimpleNamespace(monotonic=clock)):
            self.assertEqual(await self.run_pipe(), plugin.CANCELLED)
        self.assertEqual(self.paths(), [plugin.CHAT])

    async def test_pending_serializes_other_turns(self):
        self.pipe._post.side_effect = [CONFIRM, APPROVED, COMPLETE]
        started, decide = asyncio.Event(), asyncio.Event()

        async def delayed(_):
            started.set()
            await decide.wait()
            return True

        self.event.side_effect = delayed
        first = asyncio.create_task(self.run_pipe())
        await started.wait()
        self.assertEqual(await self.run_pipe(), plugin.BUSY)
        decide.set()
        self.assertEqual(await first, "합성 답변")
        self.assertEqual(self.paths(), [plugin.CHAT, plugin.APPROVE, plugin.CHAT])

    async def test_indeterminate_approval_blocks_further_requests(self):
        self.pipe._post.side_effect = [CONFIRM, OSError("private detail")]
        self.assertEqual(await self.run_pipe(), plugin.FAILED)
        self.assertEqual(await self.run_pipe(), plugin.BUSY)
        self.assertEqual(self.paths(), [plugin.CHAT, plugin.APPROVE])

    async def test_known_provider_error_after_approval_clears_the_same_route(self):
        for code, message in plugin.PROVIDER_DENIALS.items():
            with self.subTest(code=code):
                self.pipe._post.reset_mock()
                denied = (502, {"error": {"code": code, "message": "공급자 임의 본문"}})
                self.pipe._post.side_effect = [CONFIRM, APPROVED, denied, COMPLETE]
                self.assertEqual(await self.run_pipe(), message)
                self.assertEqual(self.paths(), [plugin.CHAT, plugin.APPROVE, plugin.CHAT])
                self.assertEqual(await self.run_pipe(), "합성 답변")

    async def test_ambiguous_replay_blocks_only_the_selected_gateway(self):
        selected = "https://127.0.0.1:18744"
        with tempfile.TemporaryDirectory() as workspace:
            self.pipe.routes_file = Path(workspace) / "models.json"
            self.pipe.routes_file.write_text(json.dumps({"models": [
                {"id": "cloud", "label": "Cloud", "origin": ORIGIN},
                {"id": "local", "label": "Local", "origin": selected},
            ]}), encoding="utf-8")
            self.pipe._config.side_effect = lambda model: (
                ORIGIN if model == "cloud" else selected, 18743 if model == "cloud" else 18744,
                None, "synthetic-source", "owner",
            )
            self.pipe._post.side_effect = [CONFIRM, APPROVED, OSError("lost reply"), COMPLETE]
            self.assertEqual(await self.run_pipe(body=BODY | {"model": "pipe.cloud"}), plugin.FAILED)
            self.assertEqual(await self.run_pipe(body=BODY | {"model": "pipe.cloud"}), plugin.BUSY)
            self.assertEqual(await self.run_pipe(body=BODY | {"model": "pipe.local"}), "합성 답변")
            self.assertEqual(self.paths(), [plugin.CHAT, plugin.APPROVE, plugin.CHAT, plugin.CHAT])

    async def test_published_model_selects_request_and_confirmation_gateway(self):
        selected_origin = "https://127.0.0.1:18744"
        with tempfile.TemporaryDirectory() as workspace:
            self.pipe.routes_file = Path(workspace) / "models.json"
            self.pipe.routes_file.write_text(json.dumps({"models": [
                {"id": "cli-chat", "label": "CLI", "origin": ORIGIN},
                {"id": "cloud-chat", "label": "Vertex", "origin": selected_origin},
            ]}), encoding="utf-8")
            self.assertEqual(self.pipe._list_models(), [
                {"id": "cli-chat", "name": "CLI"}, {"id": "cloud-chat", "name": "Vertex"},
            ])
            self.pipe._config.return_value = (selected_origin, 18744, None, "synthetic-source", "owner")
            self.pipe._post.side_effect = [CONFIRM, APPROVED, COMPLETE]
            self.assertEqual(await self.run_pipe(body=BODY | {"model": "pipe.cloud-chat"}), "합성 답변")
            self.pipe._config.assert_called_once_with("cloud-chat")
            first, _, replay = self.pipe._post.call_args_list
            self.assertEqual(first.args[0], replay.args[0])
            self.assertEqual(first.args[2], replay.args[2])
            self.assertEqual(json.loads(first.args[2])["model"], "cloud-chat")

    async def test_catalog_removal_while_pending_prevents_approval(self):
        with tempfile.TemporaryDirectory() as workspace:
            self.pipe.routes_file = Path(workspace) / "models.json"
            self.pipe.routes_file.write_text(json.dumps({"models": [
                {"id": "cli-chat", "label": "CLI", "origin": ORIGIN},
            ]}), encoding="utf-8")
            body = BODY | {"model": "pipe.cli-chat"}
            self.pipe._post.return_value = CONFIRM

            async def remove_model(_event):
                self.pipe.routes_file.write_text('{"models":[]}', encoding="utf-8")
                return True

            self.event.side_effect = remove_model
            self.assertEqual(await self.run_pipe(body=body), plugin.FAILED)
            self.assertEqual(await self.run_pipe(body=body), plugin.UNAVAILABLE)
            self.assertEqual(self.paths(), [plugin.CHAT])

    def test_catalog_rejects_non_local_and_ambiguous_routes(self):
        with tempfile.TemporaryDirectory() as workspace:
            path = Path(workspace) / "models.json"
            row = {"id": "cli-chat", "label": "CLI", "origin": ORIGIN}
            for models in ([row, row | {"id": "cloud-chat"}], [row | {"origin": "https://127.0.0.1:70000"}],
                           [row | {"origin": ORIGIN + "/path"}], [row | {"origin": "https://example.test:18743"}]):
                path.write_text(json.dumps({"models": models}), encoding="utf-8")
                with self.assertRaises(ValueError):
                    plugin.model_routes(path)

    def test_urls_and_malformed_confirmation_fail_closed(self):
        for link in (f"{ORIGIN}/console/confirm?token={MARK}#x",
                     f"{ORIGIN}/console/confirm?token={MARK}&token={MARK}",
                     f"https://localhost:18743/console/confirm?token={MARK}",
                     f"{ORIGIN}/console/%63onfirm?token={MARK}"):
            result = plugin.classify(200, {"prompt_airlock": {
                "decision": "confirmation_required", "approval_url": link,
            }}, ORIGIN)
            self.assertEqual(result, ("error", None))
        self.assertEqual(plugin.classify(401, CONFIRM[1], ORIGIN), ("error", None))
