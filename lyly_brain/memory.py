import sqlite3
from datetime import datetime
from pathlib import Path

DB_PATH = Path(__file__).parent / "data" / "lyly.db"


class LylyMemory:
    def __init__(self, db_path: Path = DB_PATH):
        self.db_path = db_path
        self.db_path.parent.mkdir(parents=True, exist_ok=True)
        self._init_db()

    def _conn(self):
        conn = sqlite3.connect(self.db_path)
        conn.row_factory = sqlite3.Row
        return conn

    def _init_db(self):
        with self._conn() as conn:
            conn.executescript(
                """
                CREATE TABLE IF NOT EXISTS chat_history (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    role TEXT NOT NULL,
                    text TEXT NOT NULL,
                    created_at TEXT NOT NULL
                );
                CREATE TABLE IF NOT EXISTS notes (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    content TEXT NOT NULL,
                    created_at TEXT NOT NULL
                );
                CREATE TABLE IF NOT EXISTS events (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    kind TEXT NOT NULL,
                    message TEXT NOT NULL,
                    created_at TEXT NOT NULL
                );
                CREATE TABLE IF NOT EXISTS ir_commands (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    device TEXT NOT NULL,
                    action TEXT NOT NULL,
                    protocol TEXT NOT NULL DEFAULT 'NEC',
                    code TEXT NOT NULL DEFAULT 'CHUA_HOC',
                    created_at TEXT NOT NULL
                );
                """
            )
            # Khởi tạo sẵn 4 nút mẫu phổ biến nếu bảng đang trống
            cnt = conn.execute("SELECT COUNT(*) FROM ir_commands").fetchone()[0]
            if cnt == 0:
                defaults = [
                    ("TV", "Bật / Tắt", "NEC", "CHUA_HOC"),
                    ("Quạt", "Bật / Tắt", "NEC", "CHUA_HOC"),
                    ("Điều hòa", "Bật 26°C", "AC", "CHUA_HOC"),
                    ("Điều hòa", "Tắt", "AC", "CHUA_HOC"),
                ]
                now = self._now()
                conn.executemany(
                    "INSERT INTO ir_commands (device, action, protocol, code, created_at) VALUES (?, ?, ?, ?, ?)",
                    [(d, a, p, c, now) for d, a, p, c in defaults],
                )

    def _now(self) -> str:
        return datetime.now().strftime("%Y-%m-%d %H:%M:%S")

    def add_chat(self, role: str, text: str):
        with self._conn() as conn:
            conn.execute(
                "INSERT INTO chat_history (role, text, created_at) VALUES (?, ?, ?)",
                (role, text, self._now()),
            )

    def get_recent_chat(self, limit: int = 10) -> list[dict]:
        with self._conn() as conn:
            rows = conn.execute(
                "SELECT role, text, created_at FROM chat_history ORDER BY id DESC LIMIT ?",
                (limit,),
            ).fetchall()
        return [dict(r) for r in reversed(rows)]

    def clear_chat(self):
        with self._conn() as conn:
            conn.execute("DELETE FROM chat_history")

    def add_note(self, content: str) -> int:
        with self._conn() as conn:
            cur = conn.execute(
                "INSERT INTO notes (content, created_at) VALUES (?, ?)",
                (content, self._now()),
            )
            return cur.lastrowid

    def list_notes(self, limit: int = 20) -> list[dict]:
        with self._conn() as conn:
            rows = conn.execute(
                "SELECT id, content, created_at FROM notes ORDER BY id DESC LIMIT ?",
                (limit,),
            ).fetchall()
        return [dict(r) for r in rows]

    def delete_note(self, note_id: int) -> bool:
        with self._conn() as conn:
            cur = conn.execute("DELETE FROM notes WHERE id = ?", (note_id,))
            return cur.rowcount > 0

    def add_event(self, kind: str, message: str):
        with self._conn() as conn:
            conn.execute(
                "INSERT INTO events (kind, message, created_at) VALUES (?, ?, ?)",
                (kind, message, self._now()),
            )

    def list_events(self, limit: int = 20) -> list[dict]:
        with self._conn() as conn:
            rows = conn.execute(
                "SELECT id, kind, message, created_at FROM events ORDER BY id DESC LIMIT ?",
                (limit,),
            ).fetchall()
        return [dict(r) for r in rows]

    # --- Điều khiển hồng ngoại IR 360° ---
    def list_ir_commands(self) -> list[dict]:
        with self._conn() as conn:
            rows = conn.execute(
                "SELECT id, device, action, protocol, code, created_at FROM ir_commands ORDER BY device, id"
            ).fetchall()
        return [dict(r) for r in rows]

    def upsert_ir_command(self, device: str, action: str, protocol: str = "NEC", code: str = "CHUA_HOC") -> int:
        with self._conn() as conn:
            row = conn.execute(
                "SELECT id FROM ir_commands WHERE LOWER(device)=LOWER(?) AND LOWER(action)=LOWER(?)",
                (device.strip(), action.strip()),
            ).fetchone()
            if row:
                conn.execute(
                    "UPDATE ir_commands SET protocol=?, code=?, created_at=? WHERE id=?",
                    (protocol, code, self._now(), row["id"]),
                )
                return row["id"]
            cur = conn.execute(
                "INSERT INTO ir_commands (device, action, protocol, code, created_at) VALUES (?, ?, ?, ?, ?)",
                (device.strip(), action.strip(), protocol, code, self._now()),
            )
            return cur.lastrowid

    def find_ir_command(self, device: str, action: str) -> dict | None:
        cmds = self.list_ir_commands()
        d_low, a_low = device.lower().strip(), action.lower().strip()
        for c in cmds:
            if d_low in c["device"].lower() and a_low in c["action"].lower():
                return c
        for c in cmds:
            if d_low in c["device"].lower():
                return c
        return None

    def delete_ir_command(self, cmd_id: int) -> bool:
        with self._conn() as conn:
            cur = conn.execute("DELETE FROM ir_commands WHERE id = ?", (cmd_id,))
            return cur.rowcount > 0
