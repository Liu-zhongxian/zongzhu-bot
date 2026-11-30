"""What the gateway page shows: boards, live connections and the last sentences.

The board list is kept in data/gateway_boards.json, so a board stays on the page (as not
connected) across backend restarts: since the fixed auth_key a board no longer reboots, so it
sends no OTA request after a restart. Live connections and the last sentences are memory only.
Nothing here holds keys, tokens or request headers; the page is open to the whole LAN.
"""
import json
import os
import re
import tempfile
import time
from collections import deque
from pathlib import Path

RECENT_MAX = 30
# Board types the firmware reports in OTA (board.type) -> the names used in our docs
BOARD_NAMES = (("lichuang", "立创实战派"), ("amoled-1.75", "微雪 1.75C"), ("stopwatch", "M5Stack StopWatch"),
               ("cardboard-bot", "小纸壳机器人"), ("open-xiaoai", "小米音箱 Pro"))
# Not a board: the Xiaomi speaker, straight into the backend (core/gateway/xiaoai/, type "open-xiaoai");
# "open-xiaoai-bridge" is the type it had through the old bridge (still in data/gateway_boards.json).
# No screen and no MCP, so there is nothing to read or set ("bridge" in the snapshot).
BRIDGE_TYPES = {"open-xiaoai-bridge", "open-xiaoai"}
# Types our check scripts use (tools/verify, probes): shown only while connected
SIMULATED_TYPES = {"local-test", "probe"}

BOARDS_PATH = Path("data") / "gateway_boards.json"  # relative to the server directory

_started = time.time()
_boards = {}  # device id -> type, version (from OTA), ip, wake word, last seen
_conns = {}  # id(conn) -> conn, live WebSocket connections
_recent = deque(maxlen=RECENT_MAX)
_totals = {"sentences": 0, "local": 0}


def board_name(board_type):
    for key, name in BOARD_NAMES:
        if key in (board_type or ""):
            return name
    return board_type or "未知板子"


def names() -> dict:
    """{device id: the name shown on the page} for every board seen."""
    return {device_id: board_name(info["type"]) if info.get("type") else "板子 " + device_id[-5:]
            for device_id, info in list(_boards.items())}


def load():
    try:
        data = json.loads(BOARDS_PATH.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return
    if isinstance(data, dict):
        _boards.update({k: v for k, v in data.items() if isinstance(v, dict)})


def _save():
    real = {k: v for k, v in _boards.items() if v.get("type") not in SIMULATED_TYPES}
    try:
        BOARDS_PATH.parent.mkdir(parents=True, exist_ok=True)
        fd, tmp = tempfile.mkstemp(dir=BOARDS_PATH.parent, prefix=".gateway_boards.", suffix=".tmp")
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(real, f, ensure_ascii=False, indent=2)
        os.replace(tmp, BOARDS_PATH)
    except OSError:
        pass  # the page is only a view; never let it break a connection


def note_ota(device_id, board_type, version, ip, name=""):
    """name: the firmware variant the board reports (board.name), e.g. lichuang-dev-zongzhu."""
    _boards.setdefault(device_id, {}).update(type=board_type, version=version, ip=ip, seen=time.time())
    if name:
        _boards[device_id]["name"] = name
    _save()


def connected(conn):
    _conns[id(conn)] = conn
    if conn.device_id:
        _boards.setdefault(conn.device_id, {}).update(ip=getattr(conn, "client_ip", "") or "", seen=time.time())
        _save()
        if is_bridge(conn.device_id):
            return
        from core.gateway import board_info

        board_info.start(conn)


def is_bridge(device_id):
    return _boards.get(device_id, {}).get("type") in BRIDGE_TYPES


def is_live(conn):
    return id(conn) in _conns


_linked = set()  # device ids of Xiaomi speakers connected to the backend (port 4399) right now


def speaker_linked(device_id, linked, wake=None):
    """The Xiaomi speaker is connected to the backend: listed online ("待机") even with no conversation."""
    if linked:
        _linked.add(device_id)
        if wake:
            _boards.setdefault(device_id, {})["wake"] = wake
            _save()
    else:
        _linked.discard(device_id)


_speaker_play = {}  # device id -> playing / paused / idle, from the speaker's own "playing" events


def note_speaker_play(device_id, play):
    if play in ("playing", "paused", "idle"):
        _speaker_play[device_id] = play


def note_info(device_id, info):
    """G18a: what the board reported over MCP (core/gateway/board_info.py)."""
    if device_id:
        _boards.setdefault(device_id, {})["info"] = info
        _save()


_robots = {}  # device_id -> (time, the cardboard robot's calibration state); not saved, it is only for the page


def note_robot(device_id, robot):
    """What self.robot.calibrate last answered (core/gateway/control.py robot_calibrate)."""
    if device_id:
        _robots[device_id] = (time.time(), robot)


def disconnected(conn):
    _conns.pop(id(conn), None)
    if conn.device_id in _boards:
        _boards[conn.device_id]["seen"] = time.time()
        wake = getattr(conn, "device_wake_word", None)
        if wake:
            _boards[conn.device_id]["wake"] = wake
        _save()


# A new board wake word sent from the page waits for the board to reboot and download it; the board
# only says which word it uses when it is woken. Until then the page shows the new word as pending
# (2026-11-03: it kept showing the old one until the board was woken with the new word).
WAKE_PENDING_SECONDS = 120


def note_new_wake_word(device_id, text):
    board = _boards.setdefault(device_id, {})
    board["wake_new"], board["wake_new_at"] = text, time.time()
    _save()


def _wake_of(device_id, info, conn, now):
    """(wake word to show, pending): a pending new word until the board is heard using a word."""
    heard = (getattr(conn, "device_wake_word", None) if conn else None) or info.get("wake", "")
    new = info.get("wake_new")
    if not new:
        return heard, False
    if heard == new or (heard and now - info.get("wake_new_at", 0) > WAKE_PENDING_SECONDS):
        # In use now, or the board still uses another word long after the change (the download failed)
        board = _boards.get(device_id, {})
        board.pop("wake_new", None)
        board.pop("wake_new_at", None)
        return heard, False
    return new, True


def note_asr(conn, before, after, started=None):
    """Recognised text before and after the correction table, for the sentence that follows.

    `started` (time.monotonic()) is when recognition began, i.e. when the speaker stopped;
    the time to sound is counted from there.
    """
    conn.gateway_asr = (before or "", after or "", started)


def classify(conn, text):
    """'wake' for the wake greeting, 'filter' for a repeated wake word only, else None."""
    from core.handle.grokBotHandle import extract_command, strip_wake_phrase, wake_options

    command = extract_command(text) or ""
    wake = getattr(conn, "device_wake_word", None)
    if re.sub(r"[\W_]", "", command) in [*conn.config.get("wakeup_words", []), wake]:
        return "wake"
    had, rest = strip_wake_phrase(command, **wake_options(conn))
    return "filter" if had and not rest.strip("，。！？,.!? ") else None


def not_sent_reason(message):
    """Short page label for an AI's reason not to submit (the full sentence was spoken)."""
    return "拦下重复" if message.startswith("刚才已尝试提交") else "没提交"


def begin(conn, text):
    raw, fixed, started = getattr(conn, "gateway_asr", ("", "", None))
    conn.gateway_asr = ("", "", None)
    plain = lambda s: re.sub(r"\s", "", s)
    changed = raw and plain(fixed) == plain(text) and plain(raw) != plain(fixed)
    record = {"time": time.time(), "device": getattr(conn, "device_id", None), "text": text,
              "raw": raw if changed else "",
              "layer": "upstream", "target": "上游对话", "first_audio": None, "_t": started or time.monotonic()}
    _recent.appendleft(record)
    conn.gateway_record = record
    return record


def note_wake(device_id, word, reply):
    """A device that spots its wake word itself, outside the gateway (the Xiaomi speaker, core/gateway/xiaoai/):
    listed like a board's wake."""
    _recent.appendleft({"time": time.time(), "device": device_id, "text": word, "raw": "",
                        "layer": "wake", "target": reply, "first_audio": None, "_t": time.monotonic()})


def finish(record, layer, target):
    record["layer"], record["target"] = layer, target
    if layer not in ("wake",):
        _totals["sentences"] += 1
        _totals["local"] += layer in ("skill", "filter", "call")


# G23: the AI's answer under the sentence it answers, for the "最近的话" page.
# record["reply"] = {"state": waiting | speaking | interrupted | done, "text": the answer,
#                    "upto": how much of the text has been said (characters), "since": when it started waiting}
_REPLY_PUNCTUATION = "，。；：！？、,.;:!? \n"


def _find_request(request_id):
    return next((r for r in _recent if r.get("_request") == request_id), None)


def note_request(conn, request_id):
    """The sentence was handed to an AI that answers later under this request id."""
    record = getattr(conn, "gateway_record", None)
    if record is not None:
        record["_request"] = request_id
        record["reply"] = {"state": "waiting", "text": "", "upto": 0, "since": time.time()}


def reply_text(conn, text):
    """An answer said right after the hand-over (not one that comes back later)."""
    record = getattr(conn, "gateway_record", None)
    if record is not None and text:
        record["reply"] = {"state": "done", "text": text, "upto": len(text)}


def reply_started(conn, request_id, text, question=None, target=""):
    """An answer that came back is being said (waiting.deliver). A second one for the same request
    (the AI's follow-up) is added below the first."""
    record = _find_request(request_id)
    if record is None:
        # The sentence is gone from the list (restart, or more than RECENT_MAX since): list it again
        record = {"time": time.time(), "device": getattr(conn, "device_id", None),
                  "text": question or "（之前的话）", "raw": "", "layer": "agent", "target": target,
                  "first_audio": None, "_t": time.monotonic(), "_request": request_id}
        _recent.appendleft(record)
    before = (record.get("reply") or {}).get("text", "")
    if before:
        text = before + "\n" + text
    record["reply"] = {"state": "speaking", "text": text, "upto": len(before)}
    record["_cursor"] = len(before)
    conn.gateway_reply_record = record


def reply_resumed(conn, request_id):
    """The rest of an interrupted answer is being said."""
    record = _find_request(request_id)
    if record is not None and record.get("reply"):
        record["reply"]["state"] = "speaking"
        conn.gateway_reply_record = record


def reply_sentence(conn, sentence):
    """One more sentence of the answer was sent to the device."""
    record = getattr(conn, "gateway_reply_record", None)
    reply = (record or {}).get("reply")
    if not reply or reply["state"] != "speaking":
        return
    plain = sentence.strip(_REPLY_PUNCTUATION)
    found = reply["text"].find(plain, record.get("_cursor", 0)) if plain else -1
    if found >= 0:  # not found: a sentence that is not part of the answer ("你刚才问……")
        record["_cursor"] = found
        reply["upto"] = max(reply["upto"], found + len(plain))


def reply_stopped(conn, interrupted=False):
    record = getattr(conn, "gateway_reply_record", None)
    reply = (record or {}).get("reply")
    if not reply or reply["state"] != "speaking":
        return
    if interrupted:
        reply["state"] = "interrupted"
    else:
        reply["state"], reply["upto"] = "done", len(reply["text"])
    conn.gateway_reply_record = None


def note_audio(conn):
    """First audio packet after a sentence: how long the board waited for sound."""
    record = getattr(conn, "gateway_record", None)
    if record is not None and record["first_audio"] is None:
        record["first_audio"] = round(time.monotonic() - record["_t"], 2)


def _with_play(info, device_id):
    """The speaker's playback state from its events wins over the one read every 15 s."""
    play = _speaker_play.get(device_id)
    if not info or not play or "speaker" not in info:
        return info
    return {**info, "speaker": {**info["speaker"], "play": play}}


def _state(conn, now):
    if getattr(conn, "bot_ui_waiting", False):
        since = max(getattr(conn, "bot_ui_seen_at", 0) or 0, getattr(conn, "gateway_wait_since", 0) or 0)
        return {"kind": "waiting", "seconds": int(now - since) if since else None}
    if getattr(conn, "client_is_speaking", False):
        return {"kind": "speaking"}
    return {"kind": "listening"}


def _agent(conn, device_id, configured):
    """The board's AI: chosen by calling its name (this connection or saved), else the configured one."""
    from core.gateway import agent_store

    chosen = getattr(conn, "gateway_agent", None) if conn else None
    return chosen or agent_store.get(device_id) or configured


def _agent_label(name, config):
    from core.gateway import AGENTS

    agent = AGENTS.get(name)
    return agent.label(config) if agent else (name or "上游对话")


def snapshot(config):
    now = time.time()
    gateway = config.get("gateway") or {}
    agent = gateway.get("agent", "grok_bot") or None
    live = {}
    for conn in list(_conns.values()):
        if conn.device_id:
            live.setdefault(conn.device_id, []).append(conn)
    names = {}
    boards = []
    for device_id in {*_boards, *live}:
        info = _boards.get(device_id, {})
        conns = live.get(device_id, [])
        name = board_name(info["type"]) if info.get("type") else "板子 " + device_id[-5:]
        if info.get("type") in SIMULATED_TYPES:
            name = "模拟板子（检查脚本）"
        names[device_id] = name
        if not conns and info.get("type") in SIMULATED_TYPES:
            continue
        conn = conns[-1] if conns else None
        bridge = info.get("type") in BRIDGE_TYPES
        linked = device_id in _linked
        boards.append({
            "id": device_id[-5:], "name": name, "type": info.get("type", ""), "variant": info.get("name", ""),
            "version": info.get("version", ""),
            "ip": (conn.client_ip if conn else None) or info.get("ip", ""), "online": bool(conns) or linked,
            "wake": info.get("wake", "") if bridge else _wake_of(device_id, info, conn, now)[0],
            "wake_pending": False if bridge else _wake_of(device_id, info, conn, now)[1],
            "agent": _agent_label(_agent(conn, device_id, agent), config),
            "state": _state(conn, now) if conn else {"kind": "standby" if linked else "offline"},
            "seen": info.get("seen"),
            "info": _with_play(info.get("info"), device_id) if bridge else info.get("info"),
            "bridge": bridge,
            "robot": _robots[device_id][1] if device_id in _robots else None,
        })
    boards.sort(key=lambda b: (not b["online"], b["name"]))
    recent = [{k: v for k, v in r.items() if not k.startswith("_")} | {"board": names.get(r["device"], "")}
              for r in _recent]
    for r in recent:
        r.pop("device", None)
    return {"now": now, "uptime": int(now - _started), "port": int(config.get("server", {}).get("http_port", 8003)),
            "boards": boards, "recent": recent, "totals": dict(_totals)}


load()
