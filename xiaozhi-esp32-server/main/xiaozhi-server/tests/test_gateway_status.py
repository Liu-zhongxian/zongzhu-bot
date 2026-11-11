import asyncio
import json
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

from core import gateway
from core.gateway import agent_store, status
from core.gateway.page import GatewayPageHandler

CONFIG = {"wakeup_words": ["你好宗主"], "server": {"http_port": 8003},
          "grok_bot": {"enabled": True, "config_file": "secret-webhook.json"}}


def make_conn(device="94:a9:90:2d:a3:70", **extra):
    values = dict(config=CONFIG, device_id=device, client_ip="192.168.1.20", device_wake_word="你好宗主",
                  bot_ui_waiting=False, client_is_speaking=False, logger=mock.MagicMock())
    values.update(extra)
    return SimpleNamespace(**values)


class StatusTest(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        for store in (status._boards, status._conns, status._recent, status._linked, status._speaker_play):
            store.clear()
        status._totals.update(sentences=0, local=0)
        # the board's chosen AI is read from data/agent_sessions.json; keep the real one out of it
        temp = Path(tempfile.mkdtemp())
        for target, name in ((agent_store, "agent_sessions.json"),):
            patcher = mock.patch.object(target, "PATH", temp / name)
            patcher.start()
            self.addCleanup(patcher.stop)
        patcher = mock.patch.object(status, "BOARDS_PATH", temp / "gateway_boards.json")
        patcher.start()
        self.addCleanup(patcher.stop)

    def patch_handlers(self, music=False, bot=False):
        for target, value in (("core.gateway.skills.music.command.handle_local_command", music),
                              ("core.gateway.hand_over", bot)):
            patcher = mock.patch(target, mock.AsyncMock(return_value=value))
            patcher.start()
            self.addCleanup(patcher.stop)

    async def test_each_sentence_records_the_layer_that_took_it(self):
        conn = make_conn()
        self.patch_handlers(music=True)
        await gateway.dispatch(conn, "暂停")
        self.patch_handlers(bot=True)
        await gateway.dispatch(conn, "帮我查天气")
        await gateway.dispatch(conn, "宗主。你好宗主。")
        await gateway.dispatch(conn, "你好宗主")
        recent = status.snapshot(CONFIG)["recent"]
        self.assertEqual([(r["text"], r["layer"], r["target"]) for r in recent], [
            ("你好宗主", "wake", "唤醒问候"), ("宗主。你好宗主。", "filter", "不提交"),
            ("帮我查天气", "agent", "Grok Bot"), ("暂停", "skill", "点歌")])
        # the wake greeting is not counted as something said
        self.assertEqual(status.snapshot(CONFIG)["totals"], {"sentences": 3, "local": 2})

    async def test_repeat_blocked_by_the_bot_is_not_shown_as_handed_over(self):
        conn = make_conn()

        async def bot(conn, agent, text):  # what hand_over does when the Bot blocks a repeat within 30s
            conn.gateway_not_sent = "刚才已尝试提交同一条指令，已阻止重复发送。请在 Bot 对话里查看。"
            return True

        self.patch_handlers()
        with mock.patch("core.gateway.hand_over", bot):
            await gateway.dispatch(conn, "别再放了")
        self.patch_handlers(bot=True)
        await gateway.dispatch(conn, "别再放了")  # the flag does not stick to the next sentence
        recent = status.snapshot(CONFIG)["recent"]
        self.assertEqual([(r["layer"], r["target"]) for r in recent],
                         [("agent", "Grok Bot"), ("filter", "拦下重复")])

    async def test_wake_row_shows_the_board_wake_word(self):
        self.patch_handlers()
        conn = make_conn(config=dict(CONFIG, wakeup_words=["你好宗主", "嘿你好呀"]))
        await gateway.dispatch(conn, "嘿，你好呀")  # what upstream passes on after a wake word
        self.assertEqual(status.snapshot(CONFIG)["recent"][0]["text"], "你好宗主")

    async def test_recent_keeps_the_last_thirty(self):
        self.patch_handlers(bot=True)
        conn = make_conn()
        for i in range(35):
            await gateway.dispatch(conn, f"任务 {i}")
        recent = status.snapshot(CONFIG)["recent"]
        self.assertEqual(len(recent), 30)
        self.assertEqual(recent[0]["text"], "任务 34")

    async def test_asr_original_shown_only_when_correction_changed_it(self):
        self.patch_handlers(music=True)
        conn = make_conn()
        status.note_asr(conn, "放周杰伦的请帖", "放周杰伦的晴天")
        await gateway.dispatch(conn, "放周杰伦的晴天")
        status.note_asr(conn, "暂停", "暂停")
        await gateway.dispatch(conn, "暂停")
        status.note_asr(conn, "别放了，不要了", "别放了， 不要了")  # spacing only
        await gateway.dispatch(conn, "别放了， 不要了")
        recent = status.snapshot(CONFIG)["recent"]
        self.assertEqual([r["raw"] for r in recent], ["", "", "放周杰伦的请帖"])

    async def test_first_audio_is_timed_once(self):
        self.patch_handlers(music=True)
        conn = make_conn()
        await gateway.dispatch(conn, "暂停")
        status.note_audio(conn)
        first = conn.gateway_record["first_audio"]
        await asyncio.sleep(0.02)
        status.note_audio(conn)
        self.assertIsNotNone(first)
        self.assertEqual(conn.gateway_record["first_audio"], first)

    async def test_time_to_sound_counts_from_the_end_of_speech(self):
        self.patch_handlers(music=True)
        conn = make_conn()
        status.note_asr(conn, "暂停", "暂停", status.time.monotonic() - 0.5)
        await gateway.dispatch(conn, "暂停")
        status.note_audio(conn)
        self.assertAlmostEqual(conn.gateway_record["first_audio"], 0.5, delta=0.05)

    def test_boards_online_offline_and_state(self):
        status.note_ota("94:a9:90:2d:a3:70", "lichuang-dev", "2.5.2.9", "192.168.1.20")
        status.note_ota("aa:bb:cc:dd:ee:01", "esp32-s3-touch-amoled-1.75c", "2.5.2.9", "192.168.1.21")
        status.note_ota("02:00:00:00:00:04", "local-test", "2.5.2.9", "127.0.0.1")
        live = make_conn(bot_ui_waiting=True, gateway_wait_since=status.time.time() - 12)
        status.connected(live)
        boards = status.snapshot(CONFIG)["boards"]
        # the check script's simulated board is hidden once it is not connected
        self.assertEqual([(b["name"], b["online"]) for b in boards], [("立创实战派", True), ("微雪 1.75C", False)])
        self.assertEqual(boards[0]["state"]["kind"], "waiting")
        self.assertAlmostEqual(boards[0]["state"]["seconds"], 12, delta=1)
        self.assertEqual((boards[0]["wake"], boards[0]["agent"]), ("你好宗主", "Grok Bot"))
        status.disconnected(live)
        self.assertFalse(status.snapshot(CONFIG)["boards"][0]["online"])

    def test_board_stays_on_the_page_across_a_restart(self):
        # 2026-10-25: since the fixed auth_key the board no longer reboots after a backend restart,
        # so no OTA comes in; the page used to forget it and showed it only while connected
        status.note_ota("94:a9:90:2d:a3:70", "lichuang-dev", "2.5.2.9", "192.168.1.20")
        status.note_ota("02:00:00:00:00:04", "local-test", "2.5.2.9", "127.0.0.1")
        live = make_conn()
        status.connected(live)
        status.disconnected(live)
        status._boards.clear()  # what a restart does to memory
        status.load()
        self.assertEqual(list(status._boards), ["94:a9:90:2d:a3:70"])  # check scripts are not kept
        board = status.snapshot(CONFIG)["boards"][0]
        self.assertEqual((board["name"], board["online"], board["wake"]), ("立创实战派", False, "你好宗主"))
        # a board seen only over WebSocket (no OTA since the restart) is listed too
        status.connected(make_conn(device="aa:bb:cc:dd:ee:02"))
        self.assertIn("板子 ee:02", [b["name"] for b in status.snapshot(CONFIG)["boards"]])

    def test_board_names(self):
        self.assertEqual([status.board_name(t) for t in ("lichuang-dev", "cardboard-bot-s3", "bread-compact-wifi", "")],
                         ["立创实战派", "小纸壳机器人", "bread-compact-wifi", "未知板子"])

    def test_xiaoai_speaker_is_named_and_not_read_over_mcp(self):
        # 2026-10-30: the Xiaomi speaker (then through open-xiaoai-bridge, now core/gateway/xiaoai/) has no
        # MCP, so reading board info only waited and came back empty
        status.note_ota("aa:bb:cc:dd:ee:99", "open-xiaoai-bridge", "1.6.0", "127.0.0.1")
        status.note_ota("94:a9:90:2d:a3:70", "lichuang-dev", "2.5.2.9", "192.168.1.20")
        with mock.patch("core.gateway.board_info.start") as start:
            status.connected(make_conn(device="aa:bb:cc:dd:ee:99", client_ip="127.0.0.1"))
            start.assert_not_called()
            status.connected(make_conn())
            start.assert_called_once()
        boards = {b["name"]: b for b in status.snapshot(CONFIG)["boards"]}
        self.assertTrue(boards["小米音箱 Pro"]["bridge"])
        self.assertFalse(boards["立创实战派"]["bridge"])

    def test_bot_reply_shows_under_its_sentence_as_far_as_it_was_said(self):
        # G23：交给 Bot 的话下面显示回复；跟着语音时显示到念到的那句
        conn = make_conn()
        status.begin(conn, "明天北京的天气")
        status.note_request(conn, "ESP32-1")
        self.assertEqual(self.recent()[0]["reply"]["state"], "waiting")
        status.reply_started(conn, "ESP32-1", "明天晴。后天阴，有霾。", "明天北京的天气", "Grok Bot")
        status.reply_sentence(conn, "你刚才问「明天北京的天气」")  # 前缀不是回复的一部分
        status.reply_sentence(conn, "明天晴")
        reply = self.recent()[0]["reply"]
        self.assertEqual((reply["state"], reply["text"][:reply["upto"]]), ("speaking", "明天晴"))
        status.reply_sentence(conn, "后天阴，有霾")
        status.reply_stopped(conn, interrupted=True)
        self.assertEqual(self.recent()[0]["reply"]["state"], "interrupted")
        status.reply_resumed(conn, "ESP32-1")
        status.reply_sentence(conn, "后天阴，有霾")  # 接着念：被打断的那句重念
        status.reply_stopped(conn)
        reply = self.recent()[0]["reply"]
        self.assertEqual((reply["state"], reply["upto"]), ("done", len(reply["text"])))
        self.assertEqual(len(self.recent()), 1)

    def test_reply_to_a_sentence_no_longer_listed_is_listed_again(self):
        status.reply_started(make_conn(), "ESP32-2", "答案。", "之前问的", "Grok Bot")
        record = self.recent()[0]
        self.assertEqual((record["text"], record["layer"], record["target"]), ("之前问的", "agent", "Grok Bot"))

    def test_follow_up_is_added_below_the_answer(self):
        conn = make_conn()
        status.begin(conn, "问题")
        status.note_request(conn, "ESP32-3")
        status.reply_started(conn, "ESP32-3", "第一次回答。")
        status.reply_stopped(conn)
        status.reply_started(conn, "ESP32-3", "Bot 补充：更正。")
        self.assertEqual(self.recent()[0]["reply"]["text"], "第一次回答。\nBot 补充：更正。")

    def test_speaker_wake_is_listed_like_a_board_wake(self):
        status.note_ota("aa:bb:cc:dd:ee:99", "open-xiaoai", "Client 1.0.0", "192.168.1.30")
        status.note_wake("aa:bb:cc:dd:ee:99", "你好宗主", "回「在」")
        record = self.recent()[0]
        self.assertEqual((record["board"], record["text"], record["layer"], record["target"]),
                         ("小米音箱 Pro", "你好宗主", "wake", "回「在」"))
        self.assertEqual(status.snapshot(CONFIG)["totals"]["sentences"], 0)  # 唤醒不算一句话

    def test_speaker_is_online_while_connected_even_with_no_conversation(self):
        status.note_ota("aa:bb:cc:dd:ee:99", "open-xiaoai", "Client 1.0.0", "192.168.1.30")
        status.speaker_linked("aa:bb:cc:dd:ee:99", True, "宗主、bot")
        status.note_info("aa:bb:cc:dd:ee:99", {"speaker": {"model": "OH2P", "volume": 31}})
        board = {b["name"]: b for b in status.snapshot(CONFIG)["boards"]}["小米音箱 Pro"]
        self.assertEqual((board["online"], board["state"]["kind"], board["wake"]), (True, "standby", "宗主、bot"))
        self.assertEqual(board["info"]["speaker"]["volume"], 31)
        status.speaker_linked("aa:bb:cc:dd:ee:99", False)
        board = {b["name"]: b for b in status.snapshot(CONFIG)["boards"]}["小米音箱 Pro"]
        self.assertEqual((board["online"], board["state"]["kind"]), (False, "offline"))
        self.assertEqual(board["info"]["speaker"]["model"], "OH2P")  # 断开后显示上次读到的

    def test_speaker_play_state_follows_its_events(self):
        status.note_ota("aa:bb:cc:dd:ee:99", "open-xiaoai", "Client 1.0.0", "192.168.1.30")
        status.note_info("aa:bb:cc:dd:ee:99", {"speaker": {"play": "idle", "volume": 31}})
        status.note_speaker_play("aa:bb:cc:dd:ee:99", "playing")
        board = {b["name"]: b for b in status.snapshot(CONFIG)["boards"]}["小米音箱 Pro"]
        self.assertEqual(board["info"]["speaker"], {"play": "playing", "volume": 31})
        status.note_info("aa:bb:cc:dd:ee:99", {"speaker": {"play": "idle", "volume": 31}})  # 定时读不覆盖
        board = {b["name"]: b for b in status.snapshot(CONFIG)["boards"]}["小米音箱 Pro"]
        self.assertEqual(board["info"]["speaker"]["play"], "playing")

    def test_new_board_wake_word_shows_until_the_board_uses_it(self):
        # 2026-11-03：页面上改了唤醒词，板子重启、下载后，要用新词叫醒一次页面上才变
        status.note_ota("94:a9:90:2d:a3:70", "lichuang-dev", "2.5.2.9", "192.168.1.20")
        conn = make_conn()
        status.connected(conn)
        status.note_new_wake_word("94:a9:90:2d:a3:70", "你好小赵")
        board = {b["name"]: b for b in status.snapshot(CONFIG)["boards"]}["立创实战派"]
        self.assertEqual((board["wake"], board["wake_pending"]), ("你好小赵", True))
        status.disconnected(conn)  # 重启断开时记下的是旧词，不能盖掉新词
        board = {b["name"]: b for b in status.snapshot(CONFIG)["boards"]}["立创实战派"]
        self.assertEqual((board["wake"], board["wake_pending"]), ("你好小赵", True))
        status.connected(make_conn(device_wake_word="你好小赵"))  # 用新词叫醒了
        board = {b["name"]: b for b in status.snapshot(CONFIG)["boards"]}["立创实战派"]
        self.assertEqual((board["wake"], board["wake_pending"]), ("你好小赵", False))

    def test_pending_wake_word_gives_way_when_the_board_keeps_the_old_one(self):
        status.note_ota("94:a9:90:2d:a3:70", "lichuang-dev", "2.5.2.9", "192.168.1.20")
        status.note_new_wake_word("94:a9:90:2d:a3:70", "你好小赵")
        status._boards["94:a9:90:2d:a3:70"]["wake_new_at"] -= status.WAKE_PENDING_SECONDS + 1
        status.connected(make_conn())  # 下载失败，板子还在用你好宗主
        board = {b["name"]: b for b in status.snapshot(CONFIG)["boards"]}["立创实战派"]
        self.assertEqual((board["wake"], board["wake_pending"]), ("你好宗主", False))

    def recent(self):
        return status.snapshot(CONFIG)["recent"]

    async def test_status_endpoint_is_json_and_holds_no_config_secrets(self):
        status.note_ota("94:a9:90:2d:a3:70", "lichuang-dev", "2.5.2.9", "192.168.1.20")
        status.connected(make_conn())
        response = await GatewayPageHandler(CONFIG).handle_status(None)
        body = json.loads(response.body)
        self.assertEqual(body["boards"][0]["name"], "立创实战派")
        self.assertNotIn("secret-webhook", response.body.decode())
        self.assertNotIn("94:a9:90", response.body.decode())  # only the last 5 characters
        page = await GatewayPageHandler(CONFIG).handle_page(None)
        self.assertIn("/gateway/api/status", page.text)


if __name__ == "__main__":
    unittest.main()
