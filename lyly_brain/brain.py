import io
import json
import os
import time
from typing import Any, Callable, Awaitable

import edge_tts
from google import genai
from google.genai import types

from memory import LylyMemory

VALID_MOODS = {"normal", "happy", "love", "dizzy", "surprised", "sleepy", "thinking", "alert"}

SYSTEM_PROMPT = """Bạn là Lyly — một cô bé robot thông minh, đáng yêu, đồng hành và tuần tra trong nhà.
Tính cách & cách giao tiếp:
- Xưng "em", gọi chủ nhân là "anh".
- Trả lời bằng tiếng Việt tự nhiên, ngắn gọn (1 đến 3 câu súc tích) để đọc bằng giọng nói nghe mượt mà, dễ thương.
- Không dùng markdown phức tạp (không dùng dấu sao đậm, không gạch đầu dòng dài dòng) vì câu trả lời sẽ được đọc thành tiếng.
- Luôn dùng công cụ (tools) khi cần dữ liệu thật:
  + Nếu anh hỏi nhiệt độ, độ ẩm, áp suất, pin, góc nghiêng, hay có ai trong phòng không -> BẮT BUỘC gọi `get_sensors` trước, tuyệt đối không bịa số liệu.
  + Nếu anh hỏi "nhìn xem", "cái này là gì", "trước mặt có gì", "đọc giúp anh", "kiểm tra phòng" -> BẮT BUỘC gọi `look_through_camera`.
  + Nếu anh dặn nhớ việc gì đó -> gọi `remember_note`. Nếu anh hỏi ghi nhớ -> gọi `list_notes`.
  + Nếu anh bảo bật/tắt chế độ trông nhà -> gọi `set_guard_mode`.
  + Nếu anh bảo bật/tắt TV, quạt, điều hòa hoặc hỏi điều khiển thiết bị trong nhà -> gọi `list_ir_devices` hoặc `send_ir_command`.
  + Gọi `set_mood` để đổi biểu cảm đôi mắt phù hợp với cảm xúc câu trả lời (happy, love, surprised, dizzy, sleepy, alert, normal).
"""


class LylyBrain:
    def __init__(
        self,
        memory: LylyMemory,
        fetch_sensors_fn: Callable[[], Awaitable[dict]],
        capture_image_fn: Callable[[], Awaitable[bytes | None]],
        set_mood_fn: Callable[[str], None],
        set_guard_fn: Callable[[bool], None],
        send_ir_fn: Callable[[str, str], Awaitable[dict]],
    ):
        self.memory = memory
        self.fetch_sensors_fn = fetch_sensors_fn
        self.capture_image_fn = capture_image_fn
        self.set_mood_fn = set_mood_fn
        self.set_guard_fn = set_guard_fn
        self.send_ir_fn = send_ir_fn

        self.api_key: str = os.getenv("GEMINI_API_KEY", "").strip()
        self.model_name: str = os.getenv("GEMINI_MODEL", "gemini-3.5-flash-lite").strip() or "gemini-3.5-flash-lite"
        self.tts_voice: str = os.getenv("TTS_VOICE", "vi-VN-HoaiMyNeural").strip() or "vi-VN-HoaiMyNeural"
        self.client: genai.Client | None = genai.Client(api_key=self.api_key) if self.api_key else None
        self._tts_cache: dict[str, bytes] = {}
        self._last_vision_ts: float = 0.0

    def configure_key(self, api_key: str):
        self.api_key = api_key.strip()
        self.client = genai.Client(api_key=self.api_key) if self.api_key else None

    @property
    def is_ready(self) -> bool:
        return self.client is not None

    def _tool_declarations(self) -> types.Tool:
        return types.Tool(
            function_declarations=[
                types.FunctionDeclaration(
                    name="get_sensors",
                    description="Đọc dữ liệu cảm biến thật hiện tại từ Lyly (nhiệt độ, độ ẩm, áp suất, pin INA219, góc nghiêng MPU-6050, cảm biến người PIR, cảm biến chạm TTP223).",
                    parameters=types.Schema(type=types.Type.OBJECT, properties={}),
                ),
                types.FunctionDeclaration(
                    name="look_through_camera",
                    description="Chụp một bức ảnh mới nhất từ camera OV5640 của Lyly để quan sát những gì đang ở trước mặt.",
                    parameters=types.Schema(
                        type=types.Type.OBJECT,
                        properties={
                            "focus": types.Schema(
                                type=types.Type.STRING,
                                description="Điều cần quan sát trong ảnh (ví dụ: đồ vật trước mặt, có ai không, đọc chữ).",
                            )
                        },
                    ),
                ),
                types.FunctionDeclaration(
                    name="set_mood",
                    description="Thay đổi biểu cảm đôi mắt của Lyly.",
                    parameters=types.Schema(
                        type=types.Type.OBJECT,
                        properties={
                            "mood": types.Schema(
                                type=types.Type.STRING,
                                enum=sorted(VALID_MOODS),
                                description="Tên biểu cảm đôi mắt.",
                            )
                        },
                        required=["mood"],
                    ),
                ),
                types.FunctionDeclaration(
                    name="remember_note",
                    description="Lưu một ghi chú hoặc lời nhắc vào bộ nhớ lâu dài của Lyly.",
                    parameters=types.Schema(
                        type=types.Type.OBJECT,
                        properties={
                            "content": types.Schema(type=types.Type.STRING, description="Nội dung cần ghi nhớ.")
                        },
                        required=["content"],
                    ),
                ),
                types.FunctionDeclaration(
                    name="list_notes",
                    description="Xem danh sách các ghi chú đã lưu trong bộ nhớ của Lyly.",
                    parameters=types.Schema(type=types.Type.OBJECT, properties={}),
                ),
                types.FunctionDeclaration(
                    name="set_guard_mode",
                    description="Bật hoặc tắt chế độ Trông nhà (Guard Mode) dùng PIR và Camera để canh gác.",
                    parameters=types.Schema(
                        type=types.Type.OBJECT,
                        properties={
                            "enabled": types.Schema(type=types.Type.BOOLEAN, description="true để bật, false để tắt.")
                        },
                        required=["enabled"],
                    ),
                ),
                types.FunctionDeclaration(
                    name="list_ir_devices",
                    description="Xem danh sách các thiết bị gia dụng (TV, quạt, điều hòa...) và nút lệnh hồng ngoại IR 360° đã lưu.",
                    parameters=types.Schema(type=types.Type.OBJECT, properties={}),
                ),
                types.FunctionDeclaration(
                    name="send_ir_command",
                    description="Phát tín hiệu hồng ngoại 360° để điều khiển thiết bị gia dụng trong nhà (TV, quạt, điều hòa).",
                    parameters=types.Schema(
                        type=types.Type.OBJECT,
                        properties={
                            "device": types.Schema(type=types.Type.STRING, description="Tên thiết bị, ví dụ: TV, Quạt, Điều hòa."),
                            "action": types.Schema(type=types.Type.STRING, description="Hành động, ví dụ: Bật / Tắt, Bật 26°C, Tắt."),
                        },
                        required=["device", "action"],
                    ),
                ),
            ]
        )

    async def _generate_with_fallback(self, contents: list[Any], config: types.GenerateContentConfig):
        assert self.client is not None
        candidates = [self.model_name]
        for fallback in ("gemini-3.5-flash-lite", "gemini-3.1-flash-lite", "gemini-3.8-flash"):
            if fallback not in candidates:
                candidates.append(fallback)

        last_err: Exception | None = None
        for model in candidates:
            try:
                return await self.client.aio.models.generate_content(
                    model=model,
                    contents=contents,
                    config=config,
                )
            except Exception as e:
                last_err = e
                msg = str(e).lower()
                if "429" in msg or "quota" in msg or "not found" in msg or "404" in msg:
                    continue
                raise
        raise last_err or RuntimeError("Không gọi được Gemini API")

    async def synthesize_tts(self, text: str, use_cache: bool = False) -> bytes:
        clean = text.strip()
        if not clean:
            return b""
        if use_cache and clean in self._tts_cache:
            return self._tts_cache[clean]
        buf = io.BytesIO()
        communicate = edge_tts.Communicate(clean, self.tts_voice)
        async for chunk in communicate.stream():
            if chunk["type"] == "audio":
                buf.write(chunk["data"])
        audio_bytes = buf.getvalue()
        if use_cache and audio_bytes:
            self._tts_cache[clean] = audio_bytes
        return audio_bytes

    async def ask(
        self,
        user_text: str | None = None,
        audio_bytes: bytes | None = None,
        audio_mime: str = "audio/wav",
        attach_camera: bool = False,
    ) -> dict[str, Any]:
        if not self.client:
            reply = "Anh chưa cấu hình Gemini API key ạ. Anh tạo key miễn phí trên Google AI Studio rồi dán vào mục Cài đặt giúp em nhé!"
            self.set_mood_fn("sleepy")
            return {"reply": reply, "mood": "sleepy", "used_camera": False, "tools_used": []}

        self.set_mood_fn("thinking")

        contents: list[types.Content] = []
        for item in self.memory.get_recent_chat(limit=10):
            role = "user" if item["role"] == "user" else "model"
            contents.append(types.Content(role=role, parts=[types.Part.from_text(text=item["text"])]))

        user_parts: list[types.Part] = []
        used_camera = False
        if attach_camera:
            img = await self.capture_image_fn()
            if img:
                user_parts.append(types.Part.from_bytes(data=img, mime_type="image/jpeg"))
                used_camera = True

        if audio_bytes:
            user_parts.append(types.Part.from_bytes(data=audio_bytes, mime_type=audio_mime))
            prompt_hint = user_text or "Hãy nghe đoạn âm thanh của chủ nhân bằng tiếng Việt và trả lời trực tiếp thật tự nhiên."
            user_parts.append(types.Part.from_text(text=prompt_hint))
        else:
            user_parts.append(types.Part.from_text(text=user_text or "Xin chào Lyly"))

        contents.append(types.Content(role="user", parts=user_parts))

        # Gắn sẵn snapshot cảm biến hiện tại vào system instruction để trả lời nhanh trong 1 lượt (tiết kiệm Free Tier)
        live_sensors = await self.fetch_sensors_fn()
        sys_prompt = (
            SYSTEM_PROMPT
            + "\n\nDữ liệu cảm biến thật hiện tại của Lyly (JSON):\n"
            + json.dumps(live_sensors, ensure_ascii=False)
        )

        config = types.GenerateContentConfig(
            system_instruction=sys_prompt,
            tools=[self._tool_declarations()],
            temperature=0.7,
            max_output_tokens=300,
        )

        tools_used: list[str] = []
        chosen_mood = "happy"

        # Vòng lặp tối đa 3 lượt xử lý Function Calling
        response = None
        for _ in range(3):
            response = await self._generate_with_fallback(contents, config)
            cand = response.candidates[0] if response.candidates else None
            if not cand or not cand.content or not cand.content.parts:
                break

            fn_calls = [p.function_call for p in cand.content.parts if p.function_call]
            if not fn_calls:
                break

            contents.append(cand.content)
            fn_response_parts: list[types.Part] = []
            extra_image_bytes: bytes | None = None

            for fc in fn_calls:
                name = fc.name
                args = dict(fc.args or {})
                tools_used.append(name)

                if name == "get_sensors":
                    sensor_json = await self.fetch_sensors_fn()
                    result = {"sensors": sensor_json}
                elif name == "look_through_camera":
                    img = await self.capture_image_fn()
                    if img:
                        extra_image_bytes = img
                        used_camera = True
                        result = {"status": "ok", "note": "Ảnh từ camera OV5640 được đính kèm ngay sau đây."}
                    else:
                        result = {"status": "error", "note": "Không chụp được ảnh từ ESP32-S3."}
                elif name == "set_mood":
                    m = str(args.get("mood", "happy")).lower()
                    if m in VALID_MOODS:
                        chosen_mood = m
                        self.set_mood_fn(m)
                    result = {"mood": chosen_mood}
                elif name == "remember_note":
                    note_txt = str(args.get("content", "")).strip()
                    if note_txt:
                        nid = self.memory.add_note(note_txt)
                        result = {"saved": True, "id": nid}
                    else:
                        result = {"saved": False}
                elif name == "list_notes":
                    result = {"notes": self.memory.list_notes(15)}
                elif name == "set_guard_mode":
                    enabled = bool(args.get("enabled", False))
                    self.set_guard_fn(enabled)
                    result = {"guard_mode": enabled}
                elif name == "list_ir_devices":
                    result = {"ir_commands": self.memory.list_ir_commands()}
                elif name == "send_ir_command":
                    dev = str(args.get("device", "")).strip()
                    act = str(args.get("action", "")).strip()
                    result = await self.send_ir_fn(dev, act)
                else:
                    result = {"error": f"Unknown tool: {name}"}

                fn_response_parts.append(
                    types.Part.from_function_response(name=name, response=result)
                )

            if extra_image_bytes:
                fn_response_parts.append(
                    types.Part.from_bytes(data=extra_image_bytes, mime_type="image/jpeg")
                )
            contents.append(types.Content(role="user", parts=fn_response_parts))

        reply_text = (response.text if response and response.text else "").strip()
        if not reply_text:
            reply_text = "Dạ em đã xử lý xong rồi ạ!"

        self.set_mood_fn(chosen_mood)
        self.memory.add_chat("user", user_text if user_text else "[Tin nhắn giọng nói]")
        self.memory.add_chat("model", reply_text)

        return {
            "reply": reply_text,
            "mood": chosen_mood,
            "used_camera": used_camera,
            "tools_used": tools_used,
        }

    async def analyze_guard_frame(self, jpeg_bytes: bytes) -> dict[str, Any]:
        """Phân tích ảnh trong chế độ Trông nhà (tiết kiệm Free Tier: giới hạn output ngắn)."""
        now = time.time()
        if not self.client:
            return {"has_person": True, "summary": "Phát hiện chuyển động PIR (chưa có Gemini API key để nhận diện ảnh)."}
        if now - self._last_vision_ts < 20:
            return {"has_person": False, "summary": "Đang trong thời gian chờ chống lặp."}
        self._last_vision_ts = now

        prompt = (
            "Đây là ảnh từ camera an ninh trong nhà. Trả về JSON thuần theo đúng dạng: "
            '{"has_person": true/false, "summary": "mô tả ngắn tối đa 15 từ tiếng Việt"}. '
            "Chỉ trả JSON, không giải thích thêm."
        )
        config = types.GenerateContentConfig(temperature=0.1, max_output_tokens=100)
        resp = await self._generate_with_fallback(
            [
                types.Content(
                    role="user",
                    parts=[
                        types.Part.from_bytes(data=jpeg_bytes, mime_type="image/jpeg"),
                        types.Part.from_text(text=prompt),
                    ],
                )
            ],
            config,
        )
        raw = (resp.text or "").strip().strip("`").replace("json\n", "").strip()
        try:
            parsed = json.loads(raw)
            return {
                "has_person": bool(parsed.get("has_person", False)),
                "summary": str(parsed.get("summary", raw))[:140],
            }
        except Exception:
            has_p = any(k in raw.lower() for k in ("true", "có người", "người"))
            return {"has_person": has_p, "summary": raw[:140] or "Phát hiện chuyển động trước camera."}
