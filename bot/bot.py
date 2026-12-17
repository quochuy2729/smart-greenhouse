"""Trợ lý ảo Smart Greenhouse (N01): Telegram bot dùng Claude + dữ liệu CoreIOT.

Người dùng hỏi bằng tiếng Việt, ví dụ:
  "Nhà kính giờ bao nhiêu độ?"            -> get_status
  "3 tiếng qua độ ẩm thế nào?"             -> get_history
  "Có cảnh báo gì không?"                  -> get_alarms
  "Bật quạt giúp mình" / "Đặt ngưỡng 30 độ" -> set_fan / set_temp_threshold

Ngoài hỏi đáp, bot chạy một luồng nền mỗi ALARM_POLL_S giây lấy alarm đang hoạt động trên CoreIOT và
đẩy alarm MỚI tới các chat được phép (kênh thông báo T13 không phụ thuộc Notification center).

Quyền: chỉ các chat id trong TELEGRAM_ALLOWED_CHAT_IDS được dùng bot. Khi danh sách rỗng, bot chạy ở
chế độ "chỉ trả chat id": /start vẫn in chat id để bạn điền vào .env, mọi lệnh và câu hỏi khác bị từ chối,
không tool nào được gọi.

Chạy:  cp .env.example .env  (điền khóa)  ->  python bot.py
"""
import json
import logging
import os
import threading
import time
from datetime import datetime

import anthropic
import telebot
from anthropic import beta_tool
from dotenv import load_dotenv

from coreiot_api import CoreIOT, DeviceOffline, RpcTimeout

load_dotenv()
logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
log = logging.getLogger("gh-bot")

MODEL = "claude-opus-5-5"
ALLOWED_CHATS = {int(x) for x in os.environ.get("TELEGRAM_ALLOWED_CHAT_IDS", "").split(",") if x.strip()}
HISTORY_TURNS = 10      # số lượt hỏi-đáp gần nhất giữ lại cho mỗi chat
ALARM_POLL_S = 15       # chu kỳ luồng đẩy alarm
TG_MAX_LEN = 4096       # giới hạn ký tự một tin nhắn Telegram

core = CoreIOT(os.environ["COREIOT_HOST"], os.environ["COREIOT_USERNAME"], os.environ["COREIOT_PASSWORD"],
               os.environ["COREIOT_DEVICE_ID"])
claude = anthropic.Anthropic()   # đọc ANTHROPIC_API_KEY từ môi trường
tg = telebot.TeleBot(os.environ["TELEGRAM_BOT_TOKEN"])

STATUS_KEYS = ["temperature", "humidity", "motion", "dew_point", "vpd_kpa", "ai_state", "ai_conf", "fan",
               "fan_source", "fan_auto", "temp_high", "sensor_online", "espnow_loss_pct", "current_fw_version"]
HISTORY_KEYS = {"temperature", "humidity", "dew_point", "vpd_kpa", "espnow_loss_pct"}


def fmt_ts(ms):
    return datetime.fromtimestamp(ms / 1000).strftime("%H:%M:%S %d/%m")


def authorized(chat_id) -> bool:
    """Danh sách rỗng nghĩa là KHÔNG ai được dùng (chỉ /start để lấy chat id)."""
    return chat_id in ALLOWED_CHATS


def split_text(text, limit=TG_MAX_LEN):
    """Chia tin dài thành các đoạn <= limit ký tự, ưu tiên cắt ở xuống dòng hoặc khoảng trắng."""
    parts = []
    while len(text) > limit:
        cut = text.rfind("\n", 0, limit)
        if cut < limit // 2:
            cut = text.rfind(" ", 0, limit)
        if cut < limit // 2:
            cut = limit
        parts.append(text[:cut])
        text = text[cut:].lstrip("\n ")
    if text:
        parts.append(text)
    return parts or [""]


def send_long(chat_id, text, reply_to=None):
    for i, part in enumerate(split_text(text)):
        if i == 0 and reply_to is not None:
            tg.reply_to(reply_to, part)
        else:
            tg.send_message(chat_id, part)


# ---------------- Tools Claude được gọi ----------------
@beta_tool
def get_status() -> str:
    """Lấy số đo và trạng thái mới nhất của nhà kính: nhiệt độ, độ ẩm, motion (PIR thấy có người), điểm sương, VPD,
    kết quả AI, trạng thái quạt và ai bật nó, chế độ auto, ngưỡng nhiệt độ, node cảm biến online hay không."""
    log.info("tool get_status()")
    data = core.latest(STATUS_KEYS)
    return json.dumps({k: {"value": v, "time": fmt_ts(ts)} for k, (v, ts) in data.items()}, ensure_ascii=False)


@beta_tool
def get_history(key: str, hours: float = 3) -> str:
    """Lấy lịch sử (trung bình theo từng khoảng, cũ trước mới sau) của một đại lượng.

    Args:
        key: một trong temperature, humidity, dew_point, vpd_kpa, espnow_loss_pct.
        hours: số giờ nhìn lại, từ 0.5 đến 72.
    """
    log.info("tool get_history(key=%r, hours=%r)", key, hours)
    if key not in HISTORY_KEYS:
        return "key không hợp lệ"
    hours = min(max(hours, 0.5), 72)
    pts = core.history(key, hours)
    return json.dumps([{"time": fmt_ts(ts), "value": v} for ts, v in pts], ensure_ascii=False)


@beta_tool
def get_alarms() -> str:
    """Liệt kê các cảnh báo đang hoạt động (nhiệt độ cao, nguy cơ nấm mốc, cảm biến hoặc hub mất kết nối)."""
    log.info("tool get_alarms()")
    alarms = core.active_alarms()
    for a in alarms:
        a["created"] = fmt_ts(a["created"])
        a.pop("id", None)
    return json.dumps(alarms, ensure_ascii=False) if alarms else "Không có cảnh báo nào đang hoạt động."


@beta_tool
def set_fan(on: bool) -> str:
    """Bật hoặc tắt quạt thông gió. Chỉ gọi khi người dùng yêu cầu rõ ràng.

    Args:
        on: true để bật, false để tắt.
    """
    log.info("tool set_fan(on=%r)", on)
    try:
        res = core.rpc("setFan", {"on": bool(on), "source": "assistant"})   # source theo whitelist
    except RpcTimeout:
        return "Thiết bị không phản hồi (RPC hết thời gian chờ). Không chắc quạt đã đổi trạng thái; hãy hỏi lại trạng thái sau ít giây."
    except DeviceOffline:
        return "Hub đang mất kết nối với CoreIOT nên không nhận được lệnh. Quạt chưa đổi trạng thái."
    if not isinstance(res, dict) or "fan" not in res:
        return f"Thiết bị phản hồi không như mong đợi: {res}"
    msg = f"Quạt hiện đang {'BẬT' if res['fan'] else 'TẮT'}."
    if res.get("fan") != on:
        msg += " Trạng thái quạt khác với lệnh vừa gửi."
    if res.get("fan_auto") is True:
        msg += (" Lưu ý: chế độ Auto đang bật nên RuleChain có thể tự đổi lại trạng thái quạt theo nhiệt độ/VPD."
                " Muốn giữ lệnh tay thì tắt Auto trên dashboard hoặc web của hub.")
    return msg


@beta_tool
def set_temp_threshold(celsius: float) -> str:
    """Đổi ngưỡng nhiệt độ bật quạt và phát cảnh báo. Chỉ gọi khi người dùng yêu cầu rõ ràng.

    Args:
        celsius: ngưỡng mới, từ 20 đến 45 độ C.
    """
    log.info("tool set_temp_threshold(celsius=%r)", celsius)
    if not 20 <= celsius <= 45:
        return "Ngưỡng phải nằm trong khoảng 20–45 °C."
    core.set_shared({"temp_high": celsius})
    return f"Đã đặt temp_high = {celsius} °C."


TOOLS = [get_status, get_history, get_alarms, set_fan, set_temp_threshold]

SYSTEM = (
    "Bạn là trợ lý của hệ thống Smart Greenhouse (nhà kính mini, 2 board ESP32-S3 nối ESP-NOW, dữ liệu trên "
    "CoreIOT). Trả lời bằng tiếng Việt, ngắn gọn, dùng số liệu lấy từ tool, ghi rõ thời điểm đo. "
    "Không đoán số liệu: nếu cần thì gọi tool. Chỉ bật/tắt quạt hoặc đổi ngưỡng khi người dùng yêu cầu rõ. "
    "ai_state là kết quả model TinyML chạy trên thiết bị: normal (ổn), hot (nóng), dry (khô), humid (ẩm, nguy "
    "cơ nấm), unknown (không có dữ liệu cảm biến). dew_point là điểm sương (°C), vpd_kpa là độ thiếu hụt áp "
    "suất hơi (kPa, khoảng tốt 0.45–1.25; thấp hơn là quá ẩm). fan_auto=true nghĩa là RuleChain tự điều khiển "
    "quạt. Nếu tool báo lỗi kết nối, nói thật là không lấy được dữ liệu."
)

histories: dict[int, list] = {}
histories_lock = threading.Lock()


def ask_claude(chat_id: int, text: str) -> str:
    with histories_lock:
        history = list(histories.get(chat_id, []))
    messages = history + [{"role": "user", "content": text}]
    runner = claude.beta.messages.tool_runner(
        model=MODEL,
        max_tokens=4000,
        system=SYSTEM,
        tools=TOOLS,
        messages=messages,
        output_config={"effort": "low"},          # hỏi đáp ngắn, không cần suy nghĩ sâu
        betas=["server-side-fallback-2026-07-01"],
        fallbacks="default",                      # model khác trả lời nếu bị từ chối nhầm
        max_iterations=6,
    )
    final = None
    for message in runner:
        final = message
    if final is None:
        return "Không nhận được phản hồi."
    if final.stop_reason == "refusal":
        return "Xin lỗi, mình không trả lời được câu này."
    answer = "".join(b.text for b in final.content if b.type == "text").strip() or "(không có nội dung)"

    # Chỉ lưu câu hỏi và câu trả lời cuối (dạng text) để lịch sử gọn
    with histories_lock:
        h = histories.setdefault(chat_id, [])
        h += [{"role": "user", "content": text}, {"role": "assistant", "content": answer}]
        del h[:-2 * HISTORY_TURNS]
    return answer


# ---------------- Đẩy alarm chủ động (T13) ----------------
def fmt_alarm(a, prefix="CẢNH BÁO"):
    details = a.get("details") or {}
    extra = ", ".join(f"{k}={v}" for k, v in details.items()) if isinstance(details, dict) else str(details)
    return f"{prefix} [{a['severity']}] {a['type']} lúc {fmt_ts(a['created'])}" + (f"\n{extra}" if extra else "")


def broadcast(text):
    for chat_id in ALLOWED_CHATS:
        try:
            send_long(chat_id, text)
        except Exception:
            log.exception("gửi tới chat %s lỗi", chat_id)


def alarm_watcher():
    """Mỗi ALARM_POLL_S giây: alarm có id chưa thấy -> gửi; alarm biến mất khỏi danh sách -> báo đã hết."""
    known = None   # id -> alarm; None = chưa có lần đọc đầu
    while True:
        try:
            alarms = core.active_alarms()
            current = {a["id"]: a for a in alarms if a.get("id")}
            if known is None:
                # Lần đầu: không gửi lại từng alarm cũ (tránh spam mỗi lần khởi động bot), chỉ tóm tắt
                if current:
                    broadcast("Bot khởi động. Đang có cảnh báo: " +
                              ", ".join(sorted({a["type"] for a in current.values()})))
            else:
                for aid, a in current.items():
                    if aid not in known:
                        log.info("alarm mới %s %s", a["type"], aid)
                        broadcast(fmt_alarm(a))
                for aid, a in known.items():
                    if aid not in current:
                        log.info("alarm hết %s %s", a["type"], aid)
                        broadcast(f"Đã hết cảnh báo {a['type']}.")
            known = current
        except Exception:
            log.exception("đọc alarm lỗi (thử lại sau %s s)", ALARM_POLL_S)
        time.sleep(ALARM_POLL_S)


# ---------------- Telegram handlers ----------------
@tg.message_handler(commands=["start", "help"])
def on_start(msg):
    if authorized(msg.chat.id):
        tg.reply_to(msg, f"Chào bạn! Hỏi mình về nhà kính, ví dụ: \"giờ bao nhiêu độ?\", \"có cảnh báo không?\", "
                         f"\"bật quạt\". Cảnh báo mới sẽ được gửi tự động. (chat id: {msg.chat.id})")
    else:
        tg.reply_to(msg, f"Chat id của bạn: {msg.chat.id}\nChat này chưa được cấp quyền: thêm id này vào "
                         f"TELEGRAM_ALLOWED_CHAT_IDS trong .env rồi khởi động lại bot.")


@tg.message_handler(commands=["reset"])
def on_reset(msg):
    if not authorized(msg.chat.id):
        tg.reply_to(msg, "Chat này chưa được cấp quyền.")
        return
    with histories_lock:
        histories.pop(msg.chat.id, None)
    tg.reply_to(msg, "Đã xóa lịch sử hội thoại.")


@tg.message_handler(func=lambda m: True, content_types=["text"])
def on_text(msg):
    if not authorized(msg.chat.id):
        log.info("từ chối chat %s (chưa cấp quyền)", msg.chat.id)
        tg.reply_to(msg, "Chat này chưa được cấp quyền. Gửi /start để xem chat id.")
        return
    tg.send_chat_action(msg.chat.id, "typing")
    try:
        answer = ask_claude(msg.chat.id, msg.text)
    except anthropic.RateLimitError:
        answer = "Đang quá tải, thử lại sau ít phút nhé."
    except anthropic.APIStatusError as e:
        log.exception("Claude API error")
        answer = f"Lỗi gọi Claude API ({e.status_code})."
    except anthropic.APIConnectionError:
        answer = "Không kết nối được tới Claude API."
    except Exception:
        log.exception("bot error")
        answer = "Có lỗi khi xử lý, xem log của bot."
    log.info("chat %s: %r -> %r", msg.chat.id, msg.text, answer[:120])
    send_long(msg.chat.id, answer, reply_to=msg)


if __name__ == "__main__":
    if not ALLOWED_CHATS:
        log.warning("TELEGRAM_ALLOWED_CHAT_IDS trống: chạy ở chế độ chỉ trả chat id (/start). "
                    "Mọi câu hỏi/lệnh bị từ chối, không đẩy alarm.")
    else:
        threading.Thread(target=alarm_watcher, name="alarm-watcher", daemon=True).start()
        log.info("Đẩy alarm mỗi %s s tới %d chat", ALARM_POLL_S, len(ALLOWED_CHATS))
    log.info("Bot đang chạy (model %s)", MODEL)
    tg.infinity_polling()
