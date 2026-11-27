# -*- coding: utf-8 -*-
"""
实训室设备借用管理系统 · PC 服务端
============================================================
功能：
  1. 接收 ESP32-C6 上传的借还记录（POST /api/borrow）
  2. 存入 SQLite 数据库（按 seq 去重）
  3. 提供三个网页：
     - /            设备清单（实时库存）
     - /records     借还流水
     - /stats       统计报表

启动：
  python server.py
  然后浏览器打开 http://localhost:8000
============================================================
"""

import os
import sys
import json
import sqlite3
import time
from datetime import datetime
from http.server import HTTPServer, BaseHTTPRequestHandler
from urllib.parse import urlparse, parse_qs

# ==================== 配置 ====================
PORT = 8000
DB_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "borrow.db")

# 设备清单（和固件里的 CARDS[] 对应）
DEVICES = {
    "Meter-01": {"name": "万用表", "category": "仪表", "total": 3},
    "Scope":    {"name": "示波器", "category": "仪表", "total": 2},
    "Board":    {"name": "开发板", "category": "开发工具", "total": 5},
}

# ==================== 数据库 ====================
def init_db():
    conn = sqlite3.connect(DB_FILE)
    cur = conn.cursor()

    # 借还记录表
    cur.execute("""
        CREATE TABLE IF NOT EXISTS records (
            seq         INTEGER PRIMARY KEY,
            student     TEXT NOT NULL,
            device      TEXT NOT NULL,
            action      TEXT NOT NULL,
            ts          INTEGER,
            created_at  TEXT NOT NULL
        )
    """)

    # 索引
    cur.execute("CREATE INDEX IF NOT EXISTS idx_device ON records(device)")
    cur.execute("CREATE INDEX IF NOT EXISTS idx_student ON records(student)")

    conn.commit()
    conn.close()
    print(f"[DB] 数据库就绪: {DB_FILE}")


def insert_record(seq, student, device, action, ts):
    """
    插入记录，按 seq 去重
    返回: (是否新记录, 消息)
    """
    conn = sqlite3.connect(DB_FILE)
    cur = conn.cursor()

    # 查重
    cur.execute("SELECT 1 FROM records WHERE seq = ?", (seq,))
    if cur.fetchone():
        conn.close()
        return False, "duplicate"

    # 插入
    now = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    cur.execute(
        "INSERT INTO records (seq, student, device, action, ts, created_at) "
        "VALUES (?, ?, ?, ?, ?, ?)",
        (seq, student, device, action, ts, now)
    )

    conn.commit()
    conn.close()

    print(f"[NEW] #{seq} {action} {student} -> {device} @ {now}")
    return True, "ok"


def get_device_status():
    """
    计算每台设备的当前状态
    规则：按时间顺序，最后一个动作决定状态
    """
    conn = sqlite3.connect(DB_FILE)
    cur = conn.cursor()

    # 每个设备的最后一次操作
    cur.execute("""
        SELECT device, action, student, created_at
        FROM records r1
        WHERE created_at = (
            SELECT MAX(created_at) FROM records r2 WHERE r2.device = r1.device
        )
        GROUP BY device
    """)
    last = {row[0]: {"action": row[1], "student": row[2], "time": row[3]} for row in cur.fetchall()}

    # 每台设备被借了多少次（未还）
    cur.execute("""
        SELECT device,
               SUM(CASE WHEN action = 'borrow' THEN 1 ELSE 0 END) as borrowed,
               SUM(CASE WHEN action = 'return' THEN 1 ELSE 0 END) as returned
        FROM records
        GROUP BY device
    """)
    counts = {row[0]: {"borrowed": row[1], "returned": row[2]} for row in cur.fetchall()}

    conn.close()

    result = []
    for key, info in DEVICES.items():
        c = counts.get(key, {"borrowed": 0, "returned": 0})
        out_count = max(0, c["borrowed"] - c["returned"])
        avail = max(0, info["total"] - out_count)

        l = last.get(key)
        status = "在库" if avail > 0 else "全部借出"

        result.append({
            "key": key,
            "name": info["name"],
            "category": info["category"],
            "total": info["total"],
            "available": avail,
            "out": out_count,
            "status": status,
            "last_action": l["action"] if l else None,
            "last_student": l["student"] if l else None,
            "last_time": l["time"] if l else None,
        })

    return result


def get_records(limit=100):
    conn = sqlite3.connect(DB_FILE)
    cur = conn.cursor()
    cur.execute("""
        SELECT seq, student, device, action, created_at
        FROM records
        ORDER BY created_at DESC
        LIMIT ?
    """, (limit,))
    rows = cur.fetchall()
    conn.close()
    return [
        {"seq": r[0], "student": r[1], "device": r[2], "action": r[3], "time": r[4]}
        for r in rows
    ]


def get_stats():
    conn = sqlite3.connect(DB_FILE)
    cur = conn.cursor()

    # 总览
    cur.execute("SELECT COUNT(*) FROM records")
    total = cur.fetchone()[0]

    cur.execute("SELECT COUNT(*) FROM records WHERE action = 'borrow'")
    total_borrow = cur.fetchone()[0]

    cur.execute("SELECT COUNT(*) FROM records WHERE action = 'return'")
    total_return = cur.fetchone()[0]

    # 按设备统计
    cur.execute("""
        SELECT device, COUNT(*) as cnt
        FROM records WHERE action = 'borrow'
        GROUP BY device ORDER BY cnt DESC
    """)
    by_device = [{"device": r[0], "count": r[1]} for r in cur.fetchall()]

    # 按学生统计
    cur.execute("""
        SELECT student, COUNT(*) as cnt
        FROM records WHERE action = 'borrow'
        GROUP BY student ORDER BY cnt DESC
    """)
    by_student = [{"student": r[0], "count": r[1]} for r in cur.fetchall()]

    conn.close()

    return {
        "total": total,
        "total_borrow": total_borrow,
        "total_return": total_return,
        "by_device": by_device,
        "by_student": by_student,
    }


# ==================== HTML 模板 ====================
BASE_CSS = """
<style>
* { margin:0; padding:0; box-sizing:border-box; }
body {
    font-family: -apple-system, "Microsoft YaHei", sans-serif;
    background: #0f172a; color: #e2e8f0;
    padding: 20px; line-height: 1.6;
}
.container { max-width: 1100px; margin: 0 auto; }
h1 {
    font-size: 26px; margin-bottom: 6px;
    background: linear-gradient(135deg, #60a5fa, #a78bfa);
    -webkit-background-clip: text; -webkit-text-fill-color: transparent;
}
.subtitle { color: #64748b; font-size: 13px; margin-bottom: 24px; }
nav { margin-bottom: 24px; display: flex; gap: 10px; flex-wrap: wrap; }
nav a {
    padding: 9px 18px; background: #1e293b; color: #cbd5e1;
    text-decoration: none; border-radius: 8px; font-size: 14px;
    transition: all .2s;
}
nav a:hover { background: #334155; transform: translateY(-1px); }
nav a.active {
    background: linear-gradient(135deg, #3b82f6, #8b5cf6);
    color: #fff; font-weight: 600;
}
.cards { display: grid; grid-template-columns: repeat(auto-fill, minmax(260px, 1fr)); gap: 16px; }
.card {
    background: #1e293b; border-radius: 12px; padding: 18px;
    border: 1px solid #334155; transition: all .2s;
}
.card:hover { border-color: #475569; transform: translateY(-2px); }
.card .name { font-size: 18px; font-weight: 600; margin-bottom: 4px; }
.card .cat { font-size: 12px; color: #64748b; margin-bottom: 14px; }
.card .num {
    font-size: 32px; font-weight: 700;
    background: linear-gradient(135deg, #4ade80, #22d3ee);
    -webkit-background-clip: text; -webkit-text-fill-color: transparent;
}
.card .num.warn {
    background: linear-gradient(135deg, #fb923c, #ef4444);
    -webkit-background-clip: text; -webkit-text-fill-color: transparent;
}
.card .label { font-size: 12px; color: #64748b; margin-top: 2px; }
.badge {
    display: inline-block; padding: 3px 10px; border-radius: 20px;
    font-size: 11px; font-weight: 600; margin-top: 10px;
}
.badge.ok { background: #14532d; color: #4ade80; }
.badge.out { background: #7f1d1d; color: #f87171; }
table { width: 100%; border-collapse: collapse; margin-top: 16px; }
th {
    text-align: left; padding: 12px; font-size: 12px;
    color: #94a3b8; text-transform: uppercase; letter-spacing: .5px;
    border-bottom: 2px solid #334155;
}
td { padding: 12px; border-bottom: 1px solid #1e293b; font-size: 14px; }
tr:hover td { background: #1e293b; }
.tag {
    padding: 3px 10px; border-radius: 6px;
    font-size: 12px; font-weight: 600;
}
.tag.borrow { background: #1e3a8a; color: #60a5fa; }
.tag.return { background: #14532d; color: #4ade80; }
.stat-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(180px, 1fr)); gap: 16px; margin-bottom: 24px; }
.stat-box {
    background: #1e293b; border-radius: 12px; padding: 20px;
    border: 1px solid #334155; text-align: center;
}
.stat-box .v {
    font-size: 36px; font-weight: 700;
    background: linear-gradient(135deg, #60a5fa, #a78bfa);
    -webkit-background-clip: text; -webkit-text-fill-color: transparent;
}
.stat-box .l { font-size: 13px; color: #64748b; margin-top: 4px; }
.empty { text-align: center; padding: 60px 20px; color: #475569; }
.bar {
    height: 8px; background: #334155; border-radius: 4px;
    overflow: hidden; margin-top: 6px;
}
.bar > div {
    height: 100%;
    background: linear-gradient(90deg, #3b82f6, #8b5cf6);
}
</style>
"""


def html_page(title, active, content):
    nav_items = [
        ("/", "设备清单"),
        ("/records", "借还流水"),
        ("/stats", "统计报表"),
    ]
    nav = ""
    for href, label in nav_items:
        cls = "active" if href == active else ""
        nav += f'<a href="{href}" class="{cls}">{label}</a>'

    return f"""<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{title} - 设备借用管理系统</title>
{BASE_CSS}
</head>
<body>
<div class="container">
    <h1>实训室设备借用管理系统</h1>
    <div class="subtitle">ESP32-C6 + RC522 RFID · 实时库存看板</div>
    <nav>{nav}</nav>
    {content}
</div>
</body>
</html>"""


def page_devices():
    devices = get_device_status()

    cards = ""
    for d in devices:
        num_cls = "num" if d["available"] > 0 else "num warn"
        badge_cls = "ok" if d["available"] > 0 else "out"
        cards += f"""
        <div class="card">
            <div class="name">{d['name']}</div>
            <div class="cat">{d['category']} · {d['key']}</div>
            <div class="{num_cls}">{d['available']}</div>
            <div class="label">在库 / 共 {d['total']} 台</div>
            <div class="badge {badge_cls}">{d['status']}</div>
            {f'<div class="label" style="margin-top:10px">最近：{d["last_student"]} {d["last_action"]} @ {d["last_time"]}</div>' if d['last_time'] else ''}
        </div>"""

    content = f'<div class="cards">{cards}</div>'
    return html_page("设备清单", "/", content)


def page_records():
    records = get_records(200)

    if not records:
        content = '<div class="empty">还没有借还记录<br><br>刷学生卡 → 刷设备卡 → 按按键 试试</div>'
        return html_page("借还流水", "/records", content)

    rows = ""
    for r in records:
        tag_cls = "borrow" if r["action"] == "borrow" else "return"
        tag_txt = "借出" if r["action"] == "borrow" else "归还"
        rows += f"""
        <tr>
            <td>#{r['seq']}</td>
            <td><span class="tag {tag_cls}">{tag_txt}</span></td>
            <td>{r['student']}</td>
            <td>{r['device']}</td>
            <td>{r['time']}</td>
        </tr>"""

    content = f"""
    <table>
        <thead>
            <tr><th>序号</th><th>操作</th><th>学生</th><th>设备</th><th>时间</th></tr>
        </thead>
        <tbody>{rows}</tbody>
    </table>
    <div class="subtitle" style="margin-top:16px">显示最近 {len(records)} 条记录</div>
    """
    return html_page("借还流水", "/records", content)


def page_stats():
    s = get_stats()

    # 设备统计条形图
    max_d = max([x["count"] for x in s["by_device"]], default=1)
    dev_rows = ""
    for x in s["by_device"]:
        pct = int(x["count"] / max_d * 100)
        dev_rows += f"""
        <tr>
            <td>{x['device']}</td>
            <td>{x['count']} 次</td>
            <td style="width:50%"><div class="bar"><div style="width:{pct}%"></div></div></td>
        </tr>"""

    max_s = max([x["count"] for x in s["by_student"]], default=1)
    stu_rows = ""
    for x in s["by_student"]:
        pct = int(x["count"] / max_s * 100)
        stu_rows += f"""
        <tr>
            <td>{x['student']}</td>
            <td>{x['count']} 次</td>
            <td style="width:50%"><div class="bar"><div style="width:{pct}%"></div></div></td>
        </tr>"""

    content = f"""
    <div class="stat-grid">
        <div class="stat-box"><div class="v">{s['total']}</div><div class="l">总记录数</div></div>
        <div class="stat-box"><div class="v">{s['total_borrow']}</div><div class="l">借出次数</div></div>
        <div class="stat-box"><div class="v">{s['total_return']}</div><div class="l">归还次数</div></div>
        <div class="stat-box"><div class="v">{s['total_borrow'] - s['total_return']}</div><div class="l">当前借出中</div></div>
    </div>

    <h2 style="font-size:18px;margin:24px 0 12px">按设备统计</h2>
    <table>
        <thead><tr><th>设备</th><th>借用次数</th><th>占比</th></tr></thead>
        <tbody>{dev_rows if dev_rows else '<tr><td colspan="3" class="empty">暂无数据</td></tr>'}</tbody>
    </table>

    <h2 style="font-size:18px;margin:24px 0 12px">按学生统计</h2>
    <table>
        <thead><tr><th>学生</th><th>借用次数</th><th>占比</th></tr></thead>
        <tbody>{stu_rows if stu_rows else '<tr><td colspan="3" class="empty">暂无数据</td></tr>'}</tbody>
    </table>
    """
    return html_page("统计报表", "/stats", content)


# ==================== HTTP 处理 ====================
class Handler(BaseHTTPRequestHandler):

    def log_message(self, fmt, *args):
        # 简化日志
        pass

    def _send(self, code, body, content_type="text/html; charset=utf-8"):
        if isinstance(body, str):
            body = body.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = urlparse(self.path).path

        if path == "/" or path == "/index.html":
            self._send(200, page_devices())
        elif path == "/records":
            self._send(200, page_records())
        elif path == "/stats":
            self._send(200, page_stats())
        elif path == "/api/status":
            data = get_device_status()
            self._send(200, json.dumps(data, ensure_ascii=False),
                       "application/json; charset=utf-8")
        elif path == "/api/records":
            data = get_records(200)
            self._send(200, json.dumps(data, ensure_ascii=False),
                       "application/json; charset=utf-8")
        else:
            self._send(404, "<h1>404 Not Found</h1>")

    def do_POST(self):
        path = urlparse(self.path).path

        if path != "/api/borrow":
            self._send(404, json.dumps({"error": "not found"}),
                       "application/json; charset=utf-8")
            return

        try:
            length = int(self.headers.get("Content-Length", 0))
            body = self.rfile.read(length).decode("utf-8")
            data = json.loads(body)

            seq = int(data.get("seq", 0))
            student = data.get("student", "")
            device = data.get("device", "")
            action = data.get("action", "")
            ts = int(data.get("ts", 0))

            if not seq or not student or not device or not action:
                self._send(400, json.dumps({"error": "missing fields"}),
                           "application/json; charset=utf-8")
                return

            is_new, msg = insert_record(seq, student, device, action, ts)

            if is_new:
                self._send(201, json.dumps({"status": "created", "seq": seq}),
                           "application/json; charset=utf-8")
            else:
                self._send(409, json.dumps({"status": "duplicate", "seq": seq}),
                           "application/json; charset=utf-8")

        except Exception as e:
            print(f"[ERR] {e}")
            self._send(500, json.dumps({"error": str(e)}),
                       "application/json; charset=utf-8")


# ==================== 启动 ====================
def get_local_ip():
    """获取本机局域网 IP"""
    import socket
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("8.8.8.8", 80))
        ip = s.getsockname()[0]
        s.close()
        return ip
    except Exception:
        return "127.0.0.1"


def main():
    print("=" * 60)
    print("  实训室设备借用管理系统 · PC 服务端")
    print("=" * 60)
    print()

    init_db()

    ip = get_local_ip()
    print()
    print("=" * 60)
    print(f"  本机访问:   http://localhost:{PORT}")
    print(f"  局域网访问: http://{ip}:{PORT}")
    print(f"  手机访问:   http://{ip}:{PORT}")
    print()
    print(f"  ESP32 上报地址: http://{ip}:{PORT}/api/borrow")
    print("=" * 60)
    print()
    print("按 Ctrl+C 停止")
    print()

    server = HTTPServer(("0.0.0.0", PORT), Handler)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n[停止] 服务端已关闭")
        server.shutdown()


if __name__ == "__main__":
    main()
