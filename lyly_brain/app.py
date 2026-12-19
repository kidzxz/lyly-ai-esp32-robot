import asyncio
import base64
import math
import os
import time
from contextlib import asynccontextmanager
from pathlib import Path
from typing import Any

import httpx
from dotenv import load_dotenv, set_key
from fastapi import FastAPI, File, Form, HTTPException, UploadFile
from fastapi.responses import FileResponse, JSONResponse, Response, StreamingResponse
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel

from brain import LylyBrain, VALID_MOODS
from memory import LylyMemory

BASE_DIR = Path(__file__).parent
ENV_PATH = BASE_DIR / ".env"
load_dotenv(ENV_PATH)

ESP32_URL = os.getenv("LYLY_ESP32_URL", "http://192.168.1.100").rstrip("/")
TELEGRAM_BOT_TOKEN = os.getenv("TELEGRAM_BOT_TOKEN", "").strip()
TELEGRAM_CHAT_ID = os.getenv("TELEGRAM_CHAT_ID", "").strip()

memory = LylyMemory()

state: dict[str, Any] = {
    "mood": "normal",
    "mood_until": 0.0,
    "guard_mode": False,
    "esp32_online": False,
    "sensors": {},
    "last_alert": None,
    "speech_seq": 0,
    "speech_text": "",
    "speech_audio_b64": "",
    "last_shake_ts": 0.0,
    "last_touch_ts": 0.0,
    "last_battery_warn_ts": 0.0,
    "last_guard_ts": 0.0,
    "prev_accel": None,
}

http_client: httpx.AsyncClient | None = None


def set_mood(mood: str, hold_sec: float = 12.0):
    if mood in VALID_MOODS:
        state["mood"] = mood
        state["mood_until"] = time.time() + hold_sec if mood != "normal" else 0.0


def set_guard(enabled: bool):
    state["guard_mode"] = bool(enabled)
    memory.add_event("guard", f"Chế độ Trông nhà: {'BẬT' if enabled else 'TẮT'}")


async def fetch_sensors() -> dict:
    global http_client
    assert http_client is not None
    try:
        r = await http_client.get(f"{ESP32_URL}/api/sensors", timeout=2.5)
        r.raise_for_status()
        data = r.json()
        state["esp32_online"] = True
        state["sensors"] = data
        return data
    except Exception:
        state["esp32_online"] = False
        return state["sensors"] or {"error": "Không kết nối được tới ESP32-S3"}


async def capture_image() -> bytes | None:
    global http_client
    assert http_client is not None
    try:
        r = await http_client.get(f"{ESP32_URL}/capture", timeout=5.0)
        if r.status_code == 200 and len(r.content) > 500:
            return r.content
    except Exception:
        pass
    return None


async def send_telegram_alert(caption: str, jpeg_bytes: bytes | None = None):
    global http_client
    token = os.getenv("TELEGRAM_BOT_TOKEN", TELEGRAM_BOT_TOKEN).strip()
    chat_id = os.getenv("TELEGRAM_CHAT_ID", TELEGRAM_CHAT_ID).strip()
    if not token or not chat_id or http_client is None:
        return
    try:
        if jpeg_bytes:
            await http_client.post(
                f"https://api.telegram.org/bot{token}/sendPhoto",
                data={"chat_id": chat_id, "caption": caption},
                files={"photo": ("lyly_guard.jpg", jpeg_bytes, "image/jpeg")},
                timeout=10.0,
            )
        else:
            await http_client.post(
                f"https://api.telegram.org/bot{token}/sendMessage",
                json={"chat_id": chat_id, "text": caption},
                timeout=8.0,
            )
    except Exception:
        pass


async def send_ir_command(device: str, action: str) -> dict:
    """Phát tín hiệu hồng ngoại qua ESP32-S3 (hoặc mô phỏng khi chưa gắn module IR 360°)."""
    global http_client
    cmd = memory.find_ir_command(device, action)
    if not cmd:
        return {"ok": False, "status": "not_found", "message": f"Chưa có lệnh IR cho {device} ({action})."}
    if cmd["code"] == "CHUA_HOC":
        memory.add_event("ir", f"[Mô phỏng - chờ IR 360°] {cmd['device']} → {cmd['action']}")
        return {
            "ok": True,
            "simulated": True,
            "device": cmd["device"],
            "action": cmd["action"],
            "message": f"Đã ghi nhận lệnh {cmd['device']} - {cmd['action']} ở chế độ mô phỏng (chờ gắn module hồng ngoại 360° và học mã remote).",
        }
    try:
        assert http_client is not None
        r = await http_client.get(
            f"{ESP32_URL}/api/ir/send",
            params={"protocol": cmd["protocol"], "code": cmd["code"]},
            timeout=3.0,
        )
        if r.status_code == 200:
            memory.add_event("ir", f"Đã phát IR 360°: {cmd['device']} → {cmd['action']}")
            return {"ok": True, "simulated": False, "device": cmd["device"], "action": cmd["action"]}
    except Exception:
        pass
    memory.add_event("ir", f"[Chờ phần cứng IR] {cmd['device']} → {cmd['action']}")
    return {
        "ok": False,
        "simulated": True,
        "device": cmd["device"],
        "action": cmd["action"],
        "message": "ESP32-S3 chưa bật endpoint phát IR 360° (đang chờ module IR về).",
    }


brain = LylyBrain(
    memory=memory,
    fetch_sensors_fn=fetch_sensors,
    capture_image_fn=capture_image,
    set_mood_fn=lambda m: set_mood(m, 14.0),
    set_guard_fn=set_guard,
    send_ir_fn=send_ir_command,
)


async def push_spontaneous_speech(text: str, mood: str):
    set_mood(mood, 10.0)
    try:
        audio = await brain.synthesize_tts(text, use_cache=True)
        b64 = base64.b64encode(audio).decode("ascii") if audio else ""
    except Exception:
        b64 = ""
    state["speech_seq"] += 1
    state["speech_text"] = text
    state["speech_audio_b64"] = b64


async def sensor_watchdog_loop():
    """Chạy nền 1.5s/lần: xử lý cảm xúc vật lý (MPU-6050, TTP223, INA219) và Guard Mode (PIR + OV5640)."""
    while True:
        try:
            s = await fetch_sensors()
            now = time.time()

            # Tự đưa mắt về bình thường sau khi hết thời gian giữ biểu cảm
            if state["mood"] != "normal" and state["mood_until"] > 0 and now > state["mood_until"]:
                state["mood"] = "normal"
                state["mood_until"] = 0.0

            if state["esp32_online"] and isinstance(s, dict):
                # 1. Phản xạ MPU-6050 (nghiêng mạnh hoặc lắc)
                mpu = s.get("mpu") or {}
                if mpu.get("ok"):
                    pitch = abs(float(mpu.get("pitch", 0)))
                    roll = abs(float(mpu.get("roll", 0)))
                    ax, ay, az = float(mpu.get("ax", 0)), float(mpu.get("ay", 0)), float(mpu.get("az", 1))
                    mag = math.sqrt(ax * ax + ay * ay + az * az)
                    shaken = abs(mag - 1.0) > 0.55
                    tilted = pitch > 40.0 or roll > 40.0

                    if (shaken or tilted) and (now - state["last_shake_ts"] > 15.0):
                        state["last_shake_ts"] = now
                        msg = "Ôi anh đừng lắc em, em chóng mặt quá!" if shaken else "Ơ em đang bị nghiêng rồi anh ơi!"
                        memory.add_event("mpu", f"MPU-6050: pitch={pitch:.0f}°, roll={roll:.0f}°")
                        await push_spontaneous_speech(msg, "dizzy")

                # 2. Phản xạ chạm đầu TTP223
                if s.get("touch") and (now - state["last_touch_ts"] > 8.0):
                    state["last_touch_ts"] = now
                    memory.add_event("touch", "Chủ nhân vừa vuốt đầu Lyly")
                    await push_spontaneous_speech("Hihi, em thích được anh xoa đầu lắm!", "love")

                # 3. Cảnh báo pin yếu INA219 (áp dụng cho pin 2S 18650: 4.0V < V < 6.8V)
                ina = s.get("ina") or {}
                if ina.get("ok"):
                    v = float(ina.get("v", 0))
                    if 4.0 < v < 6.8 and (now - state["last_battery_warn_ts"] > 300.0):
                        state["last_battery_warn_ts"] = now
                        memory.add_event("battery", f"Pin yếu: {v:.2f}V")
                        await push_spontaneous_speech("Anh ơi em sắp hết pin rồi, anh sạc giúp em nhé!", "sleepy")

                # 4. Chế độ Trông nhà (Guard Mode): PIR + OV5640 + Gemini Vision + Telegram
                if state["guard_mode"] and s.get("motion") and (now - state["last_guard_ts"] > 30.0):
                    state["last_guard_ts"] = now
                    jpeg = await capture_image()
                    if jpeg:
                        res = await brain.analyze_guard_frame(jpeg)
                        summary = res.get("summary", "Phát hiện chuyển động.")
                        if res.get("has_person"):
                            set_mood("alert", 20.0)
                            state["last_alert"] = {
                                "time": time.strftime("%H:%M:%S"),
                                "summary": summary,
                                "image_b64": base64.b64encode(jpeg).decode("ascii"),
                            }
                            memory.add_event("alert", f"Trông nhà phát hiện người: {summary}")
                            await send_telegram_alert(f"🚨 Lyly phát hiện có người: {summary}", jpeg)
                            await push_spontaneous_speech(f"Cảnh báo! Em thấy có người: {summary}", "alert")
                        else:
                            memory.add_event("guard", f"PIR kích hoạt nhưng không thấy người ({summary})")
        except Exception:
            pass

        await asyncio.sleep(0.5)


@asynccontextmanager
async def lifespan(_app: FastAPI):
    global http_client
    http_client = httpx.AsyncClient()
    task = asyncio.create_task(sensor_watchdog_loop())
    try:
        yield
    finally:
        task.cancel()
        await http_client.aclose()


app = FastAPI(title="Lyly AI Brain", lifespan=lifespan)
app.mount("/static", StaticFiles(directory=BASE_DIR / "static"), name="static")


class ChatRequest(BaseModel):
    message: str
    use_camera: bool = False


class GuardRequest(BaseModel):
    enabled: bool


class MoodRequest(BaseModel):
    mood: str


class IRCommandRequest(BaseModel):
    device: str
    action: str
    protocol: str = "NEC"
    code: str = "CHUA_HOC"


class IRSendRequest(BaseModel):
    device: str
    action: str


class ConfigRequest(BaseModel):
    gemini_api_key: str | None = None
    esp32_url: str | None = None
    telegram_bot_token: str | None = None
    telegram_chat_id: str | None = None


@app.get("/")
async def index():
    return FileResponse(BASE_DIR / "static" / "index.html")


@app.get("/api/state")
async def get_state():
    return {
        "mood": state["mood"],
        "guard_mode": state["guard_mode"],
        "esp32_online": state["esp32_online"],
        "esp32_url": ESP32_URL,
        "gemini_ready": brain.is_ready,
        "gemini_model": brain.model_name,
        "telegram_ready": bool(os.getenv("TELEGRAM_BOT_TOKEN") and os.getenv("TELEGRAM_CHAT_ID")),
        "sensors": state["sensors"],
        "last_alert": state["last_alert"],
        "speech": {
            "seq": state["speech_seq"],
            "text": state["speech_text"],
            "audio_b64": state["speech_audio_b64"],
        },
        "notes": memory.list_notes(10),
        "events": memory.list_events(12),
        "ir_commands": memory.list_ir_commands(),
    }


@app.post("/api/chat")
async def api_chat(req: ChatRequest):
    try:
        result = await brain.ask(user_text=req.message, attach_camera=req.use_camera)
        audio = await brain.synthesize_tts(result["reply"])
        result["audio_b64"] = base64.b64encode(audio).decode("ascii") if audio else ""
        return result
    except Exception as e:
        raise HTTPException(status_code=500, detail=str(e))


@app.post("/api/voice")
async def api_voice(
    audio: UploadFile = File(...),
    use_camera: bool = Form(False),
):
    try:
        raw = await audio.read()
        mime = audio.content_type or "audio/webm"
        result = await brain.ask(audio_bytes=raw, audio_mime=mime, attach_camera=use_camera)
        tts = await brain.synthesize_tts(result["reply"])
        result["audio_b64"] = base64.b64encode(tts).decode("ascii") if tts else ""
        return result
    except Exception as e:
        raise HTTPException(status_code=500, detail=str(e))


@app.post("/api/listen-esp32")
async def api_listen_esp32(sec: int = 4, use_camera: bool = False):
    """Thu âm trực tiếp từ Mic INMP441 trên ESP32-S3 rồi đưa Gemini nghe và trả lời."""
    assert http_client is not None
    sec = max(2, min(sec, 7))
    try:
        set_mood("thinking", 10.0)
        r = await http_client.get(f"{ESP32_URL}/api/record?sec={sec}", timeout=sec + 8.0)
        if r.status_code != 200 or len(r.content) < 1000:
            raise HTTPException(status_code=502, detail="Không thu được âm thanh từ Mic INMP441 trên ESP32-S3.")
        result = await brain.ask(audio_bytes=r.content, audio_mime="audio/wav", attach_camera=use_camera)
        tts = await brain.synthesize_tts(result["reply"])
        result["audio_b64"] = base64.b64encode(tts).decode("ascii") if tts else ""
        return result
    except HTTPException:
        raise
    except Exception as e:
        raise HTTPException(status_code=500, detail=str(e))


@app.post("/api/guard")
async def api_guard(req: GuardRequest):
    set_guard(req.enabled)
    return {"guard_mode": state["guard_mode"]}


@app.post("/api/mood")
async def api_mood(req: MoodRequest):
    if req.mood not in VALID_MOODS:
        raise HTTPException(status_code=400, detail="Mood không hợp lệ")
    set_mood(req.mood, 15.0)
    return {"mood": state["mood"]}


@app.delete("/api/notes/{note_id}")
async def api_delete_note(note_id: int):
    return {"deleted": memory.delete_note(note_id)}


@app.get("/api/ir/commands")
async def api_ir_list():
    return {"commands": memory.list_ir_commands()}


@app.post("/api/ir/commands")
async def api_ir_add(req: IRCommandRequest):
    cid = memory.upsert_ir_command(req.device, req.action, req.protocol, req.code)
    memory.add_event("ir", f"Lưu nút IR: {req.device} - {req.action}")
    return {"id": cid, "commands": memory.list_ir_commands()}


@app.post("/api/ir/send")
async def api_ir_send(req: IRSendRequest):
    return await send_ir_command(req.device, req.action)


@app.post("/api/ir/learn")
async def api_ir_learn(req: IRSendRequest):
    """Gọi ESP32-S3 học mã từ remote thật khi đã gắn module thu phát IR 360°."""
    assert http_client is not None
    try:
        r = await http_client.get(f"{ESP32_URL}/api/ir/learn", timeout=8.0)
        if r.status_code == 200:
            data = r.json()
            proto = str(data.get("protocol", "RAW"))
            code = str(data.get("code", ""))
            if code:
                memory.upsert_ir_command(req.device, req.action, proto, code)
                memory.add_event("ir", f"Học thành công IR: {req.device} - {req.action} ({proto})")
                return {"ok": True, "protocol": proto, "code": code}
    except Exception:
        pass
    return {
        "ok": False,
        "message": "Chưa nhận được tín hiệu học lệnh — module thu phát hồng ngoại 360° đang chờ hàng về & gắn lên ESP32-S3.",
    }


@app.delete("/api/ir/commands/{cmd_id}")
async def api_ir_delete(cmd_id: int):
    return {"deleted": memory.delete_ir_command(cmd_id)}


@app.post("/api/chat/clear")
async def api_clear_chat():
    memory.clear_chat()
    return {"ok": True}


@app.post("/api/config")
async def api_config(req: ConfigRequest):
    global ESP32_URL
    if not ENV_PATH.exists():
        ENV_PATH.write_text("", encoding="utf-8")
    if req.gemini_api_key is not None and req.gemini_api_key.strip():
        key = req.gemini_api_key.strip()
        set_key(str(ENV_PATH), "GEMINI_API_KEY", key)
        os.environ["GEMINI_API_KEY"] = key
        brain.configure_key(key)
    if req.esp32_url is not None and req.esp32_url.strip():
        ESP32_URL = req.esp32_url.strip().rstrip("/")
        set_key(str(ENV_PATH), "LYLY_ESP32_URL", ESP32_URL)
        os.environ["LYLY_ESP32_URL"] = ESP32_URL
    if req.telegram_bot_token is not None:
        t = req.telegram_bot_token.strip()
        set_key(str(ENV_PATH), "TELEGRAM_BOT_TOKEN", t)
        os.environ["TELEGRAM_BOT_TOKEN"] = t
    if req.telegram_chat_id is not None:
        c = req.telegram_chat_id.strip()
        set_key(str(ENV_PATH), "TELEGRAM_CHAT_ID", c)
        os.environ["TELEGRAM_CHAT_ID"] = c
    return {"gemini_ready": brain.is_ready, "esp32_url": ESP32_URL}


@app.get("/api/camera/capture")
async def proxy_capture():
    img = await capture_image()
    if not img:
        raise HTTPException(status_code=502, detail="Camera offline")
    return Response(content=img, media_type="image/jpeg")


@app.get("/api/camera/control")
async def proxy_cam_control(var: str, val: int):
    assert http_client is not None
    r = await http_client.get(f"{ESP32_URL}/control", params={"var": var, "val": val}, timeout=3.0)
    return JSONResponse({"ok": r.status_code == 200})


@app.get("/api/camera/stream")
async def proxy_stream():
    """Proxy luồng MJPEG từ ESP32-S3 port 81 qua cùng cổng 8080 (tiện cho truy cập từ xa)."""
    stream_url = f"{ESP32_URL}:81/stream"

    async def gen():
        async with httpx.AsyncClient(timeout=None) as stream_client:
            async with stream_client.stream("GET", stream_url) as r:
                async for chunk in r.aiter_bytes(chunk_size=4096):
                    yield chunk

    return StreamingResponse(gen(), media_type="multipart/x-mixed-replace;boundary=frame")
