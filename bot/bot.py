"""Trợ lý ảo Smart Greenhouse (N01): Telegram bot dùng Claude + dữ liệu CoreIOT.

Người dùng hỏi bằng tiếng Việt, ví dụ:
  "Nhà kính giờ bao nhiêu độ?"            -> get_status
  "3 tiếng qua độ ẩm thế nào?"             -> get_history
  "Có cảnh báo gì không?"                  -> get_alarms
  "Bật quạt giúp mình" / "Đặt ngưỡng 30 độ" -> set_fan / set_temp_threshold

Chạy:  cp .env.example .env  (điền khóa)  ->  python bot.py
"""
import json
import logging
import os
from datetime import datetime

import anthropic
import telebot
from anthropic import beta_tool
from dotenv import load_dotenv

from coreiot_api import CoreIOT

load_dotenv()
logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
log = logging.getLogger("gh-bot")

MODEL = "claude-opus-5-5"
ALLOWED_CHATS = {int(x) for x in os.environ.get("TELEGRAM_ALLOWED_CHAT_IDS", "").split(",") if x.strip()}
HISTORY_TURNS = 10   # số lượt hỏi-đáp gần nhất giữ lại cho mỗi chat

core = CoreIOT(os.environ["COREIOT_HOST"], os.environ["COREIOT_USERNAME"], os.environ["COREIOT_PASSWORD"],
               os.environ["COREIOT_DEVICE_ID"])
claude = anthropic.Anthropic()   # đọc ANTHROPIC_API_KEY từ môi trường
tg = telebot.TeleBot(os.environ["TELEGRAM_BOT_TOKEN"])

STATUS_KEYS = ["temperature", "humidity", "light", "ai_state", "ai_conf", "fan", "fan_auto", "temp_high",
               "sensor_online", "espnow_loss_pct", "current_fw_version"]


def fmt_ts(ms):
    return datetime.fromtimestamp(ms / 1000).strftime("%H:%M:%S %d/%m")


# ---------------- Tools Claude được gọi ----------------
@beta_tool
def get_status() -> str:
    """Lấy số đo và trạng thái mới nhất của nhà kính: nhiệt độ, độ ẩm, ánh sáng, kết quả AI,
    trạng thái quạt, chế độ auto, ngưỡng nhiệt độ, node cảm biến online hay không."""
    data = core.latest(STATUS_KEYS)
    return json.dumps({k: {"value": v, "time": fmt_ts(ts)} for k, (v, ts) in data.items()}, ensure_ascii=False)


@beta_tool
def get_history(key: str, hours: float = 3) -> str:
    """Lấy lịch sử (trung bình theo từng khoảng) của một đại lượng.

    Args:
        key: một trong temperature, humidity, light, espnow_loss_pct.
        hours: số giờ nhìn lại, từ 0.5 đến 72.
    """
    if key not in {"temperature", "humidity", "light", "espnow_loss_pct"}:
        return "key không hợp lệ"
    hours = min(max(hours, 0.5), 72)
    pts = core.history(key, hours)
    return json.dumps([{"time": fmt_ts(ts), "value": v} for ts, v in pts], ensure_ascii=False)


@beta_tool
def get_alarms() -> str:
    """Liệt kê các cảnh báo đang hoạt động (nhiệt độ cao, nguy cơ nấm mốc, cảm biến mất kết nối)."""
    alarms = core.active_alarms()
    for a in alarms:
        a["created"] = fmt_ts(a["created"])
    return json.dumps(alarms, ensure_ascii=False) if alarms else "Không có cảnh báo nào đang hoạt động."


@beta_tool
def set_fan(on: bool) -> str:
    """Bật hoặc tắt quạt thông gió. Chỉ gọi khi người dùng yêu cầu rõ ràng.

    Args:
        on: true để bật, false để tắt.
    """
    res = core.rpc("setFan", {"on": on, "source": "assistant"})
    return f"Thiết bị phản hồi: {res}"


@beta_tool
def set_temp_threshold(celsius: float) -> str:
    """Đổi ngưỡng nhiệt độ bật quạt và phát cảnh báo. Chỉ gọi khi người dùng yêu cầu rõ ràng.

    Args:
        celsius: ngưỡng mới, từ 20 đến 45 độ C.
    """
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
    "cơ nấm). Nếu tool báo lỗi kết nối, nói thật là không lấy được dữ liệu."
)

histories: dict[int, list] = {}


def ask_claude(chat_id: int, text: str) -> str:
    history = histories.setdefault(chat_id, [])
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
    history += [{"role": "user", "content": text}, {"role": "assistant", "content": answer}]
    del history[:-2 * HISTORY_TURNS]
    return answer


@tg.message_handler(commands=["start", "help"])
def on_start(msg):
    tg.reply_to(msg, f"Chào bạn! Hỏi mình về nhà kính, ví dụ: \"giờ bao nhiêu độ?\", \"có cảnh báo không?\", "
                     f"\"bật quạt\". (chat id: {msg.chat.id})")


@tg.message_handler(commands=["reset"])
def on_reset(msg):
    histories.pop(msg.chat.id, None)
    tg.reply_to(msg, "Đã xóa lịch sử hội thoại.")


@tg.message_handler(func=lambda m: True, content_types=["text"])
def on_text(msg):
    if ALLOWED_CHATS and msg.chat.id not in ALLOWED_CHATS:
        tg.reply_to(msg, "Chat này chưa được cấp quyền.")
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
    tg.reply_to(msg, answer)


if __name__ == "__main__":
    if not ALLOWED_CHATS:
        log.warning("TELEGRAM_ALLOWED_CHAT_IDS trống: ai biết tên bot cũng điều khiển được quạt!")
    log.info("Bot đang chạy (model %s)", MODEL)
    tg.infinity_polling()
