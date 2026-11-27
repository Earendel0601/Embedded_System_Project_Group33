"""
Mock ระบบเฝ้าระวังผู้สวมมาสคอต (ไม่ต้องมีบอร์ด)
- จำลองเซ็นเซอร์: อุณหภูมิร่างกาย, ชีพจร, อุณหภูมิ/ความชื้นในชุด, สถานะแอร์
- ตรรกะแจ้งเตือน: 2 ระดับ (เตือน/อันตราย), ต้องเกินต่อเนื่อง, cooldown, เมลตอนกลับมาปกติ
- ค่าเริ่มต้น: "dry-run" แสดงอีเมลในหน้าจอและบันทึกลงโฟลเดอร์ outbox/ (ไม่ส่งจริง)
- ส่งเมลจริงได้โดยตั้ง environment variable (ดูด้านล่าง) แล้วรันด้วย --send

สถาปัตยกรรมแบบ Interrupt-driven I/O (ไม่มี busy polling):
    [เซ็นเซอร์วัดเสร็จ] --interrupt--> sensor_isr()  (สั้นมาก: แค่ใส่ข้อมูลลงคิว)
                                            |
                                        event_q (คิว)
                                            |
    main loop: event_q.get()  <- หลับรอแบบ blocking จนกว่าจะมีข้อมูล
               -> evaluate() / ตรวจ sustain, cooldown / ส่งอีเมล   (deferred processing)
เทียบกับ ESP32 จริง: attachInterrupt() หรือ hardware timer -> ISR ตั้ง flag/ส่งเข้า queue
(xQueueSendFromISR) -> FreeRTOS task รอ xQueueReceive() แล้วค่อยประมวลผลและส่งเมล

รัน:
    python mock_mascot.py              # จำลองเร็ว 1 วินาที = 1 tick ไม่ต้องรอจริง
    python mock_mascot.py --realtime   # รอจริงทีละ 1 วินาที
    python mock_mascot.py --send       # ส่งอีเมลจริงผ่าน SMTP

ส่งเมลจริง (Gmail ต้องใช้ App Password):
    export SMTP_USER="your@gmail.com"
    export SMTP_PASS="app-password-16หลัก"
    export MAIL_TO="staff@example.com"
"""
import argparse
import os
import random
import queue
import smtplib
import threading
import time
from datetime import datetime
from email.message import EmailMessage
from pathlib import Path

# ---------- ค่าที่ปรับได้ ----------
AGE = 25
HR_MAX = 220 - AGE
SUSTAIN_SEC = 10        # ต้องเกินเกณฑ์ต่อเนื่องกี่วินาทีถึงส่ง
COOLDOWN_SEC = 180      # ส่งซ้ำได้ทุกกี่วินาที
SIM_DURATION = 1500     # ระยะเวลาจำลอง (วินาที) = 25 นาที
AC_FAIL_AT = 600        # วินาทีที่แอร์ในชุดเสีย
AC_RESTORE_AT = 1100    # วินาทีที่ทีมงานเข้าช่วย (ถอดหัว/แอร์กลับมา) ค่าเริ่มลดลง

random.seed(7)


# ---------- ตัวจำลองเซ็นเซอร์ ----------
class MascotSim:
    def __init__(self):
        self.body_t = 36.8
        self.bpm = 85.0
        self.suit_t = 31.0
        self.hum = 60.0
        self.ac_on = True

    def step(self, t):
        self.ac_on = t < AC_FAIL_AT or t >= AC_RESTORE_AT
        # ช่วงแอร์ทำงาน ค่าไต่ช้า / แอร์เสียแล้วไต่เร็ว
        k = 1.0 if self.ac_on else 3.5
        self.suit_t += (0.004 * k) + random.uniform(-0.05, 0.05)
        self.hum += (0.015 * k) + random.uniform(-0.2, 0.2)
        self.body_t += (0.0008 * k) + random.uniform(-0.01, 0.01)
        self.bpm += (0.06 * k) + random.uniform(-2.5, 2.5)
        # หลังทีมงานเข้าช่วย ค่าจะกลับลงมา
        if t >= AC_RESTORE_AT:
            self.suit_t -= 0.05
            self.hum -= 0.12
            self.body_t -= 0.004
            self.bpm -= 0.35
        self.hum = max(30, min(99, self.hum))
        self.bpm = max(60, self.bpm)
        return dict(body_t=round(self.body_t, 1), bpm=int(self.bpm),
                    suit_t=round(self.suit_t, 1), hum=round(self.hum),
                    ac_on=self.ac_on)


# ---------- ประเมินระดับความเสี่ยง ----------
def evaluate(r):
    reasons = []
    level = "ปกติ"
    if r["body_t"] >= 38.5 or r["bpm"] > 0.95 * HR_MAX:
        level = "อันตราย"
    elif (r["body_t"] >= 37.5 or r["bpm"] > 0.85 * HR_MAX
          or (r["suit_t"] >= 38 and r["hum"] >= 80)):
        level = "เตือน"
    if r["body_t"] >= 37.5:
        reasons.append(f"อุณหภูมิร่างกายสูง ({r['body_t']} C)")
    if r["bpm"] > 0.85 * HR_MAX:
        reasons.append(f"ชีพจรสูง ({r['bpm']} bpm)")
    if r["suit_t"] >= 38 and r["hum"] >= 80:
        reasons.append(f"ในชุดร้อนและชื้น ({r['suit_t']} C / {r['hum']}%)")
    if not r["ac_on"] and level != "ปกติ":
        reasons.append("ระบบแอร์ในชุดหยุดทำงาน")
    return level, reasons


# ---------- ส่งอีเมล ----------
def build_mail(level, reasons, r, sim_time):
    msg = EmailMessage()
    msg["Subject"] = f"[{level}] ผู้สวมมาสคอต" + (
        " กลับมาปกติแล้ว" if level == "ปกติ" else " มีความเสี่ยง")
    msg["From"] = os.getenv("SMTP_USER", "mascot-monitor@example.com").strip()
    msg["To"] = os.getenv("MAIL_TO", "staff@example.com").strip()
    body = [
        f"เวลาในการจำลอง: นาทีที่ {sim_time // 60}:{sim_time % 60:02d}",
        f"ระดับ: {level}",
        "",
        f"อุณหภูมิร่างกาย: {r['body_t']} C",
        f"ชีพจร: {r['bpm']} bpm (สูงสุดโดยประมาณ {HR_MAX})",
        f"อุณหภูมิในชุด: {r['suit_t']} C",
        f"ความชื้นในชุด: {r['hum']} %",
        f"แอร์: {'ทำงาน' if r['ac_on'] else 'หยุดทำงาน'}",
    ]
    if reasons:
        body += ["", "สาเหตุ:"] + [f"- {x}" for x in reasons]
    if level == "อันตราย":
        body += ["", "ให้พาผู้สวมออกจากชุดและพักทันที"]
    msg.set_content("\n".join(body))
    return msg


def smtp_send(msg):
    user = os.environ["SMTP_USER"].strip()
    pw = os.environ["SMTP_PASS"].replace(" ", "")
    try:
        with smtplib.SMTP_SSL("smtp.gmail.com", 465, timeout=20) as s:
            s.login(user, pw)
            s.send_message(msg)
    except (smtplib.SMTPServerDisconnected, OSError):
        # ลองอีกทางหนึ่ง: พอร์ต 587 + STARTTLS
        with smtplib.SMTP("smtp.gmail.com", 587, timeout=20) as s:
            s.starttls()
            s.login(user, pw)
            s.send_message(msg)


def deliver(msg, send_real, outbox, idx):
    if send_real:
        try:
            smtp_send(msg)
            print("   -> ส่งอีเมลจริงแล้ว")
        except KeyError as e:
            print(f"   -> ส่งไม่ได้: ยังไม่ได้ตั้งตัวแปร {e} (set SMTP_USER / SMTP_PASS / MAIL_TO)")
        except smtplib.SMTPAuthenticationError:
            print("   -> ส่งไม่ได้: Gmail ไม่รับรหัสผ่าน (ต้องเป็น App Password 16 ตัว ไม่ใช่รหัสปกติ)")
        except Exception as e:
            print(f"   -> ส่งไม่ได้: {type(e).__name__}: {e}")
            print("      (บัญชีองค์กร/มหาวิทยาลัยมักปิด App Password ให้ลองใช้ Gmail ส่วนตัวแทน)")
    else:
        outbox.mkdir(exist_ok=True)
        path = outbox / f"mail_{idx:02d}.eml"
        path.write_bytes(bytes(msg))
        print(f"   -> [dry-run] บันทึกอีเมลที่ {path}")


# ---------- Interrupt-driven I/O ----------
event_q = queue.Queue()   # ที่ ISR ฝากข้อมูลไว้ให้ main loop มาประมวลผลทีหลัง
isr_count = 0             # นับจำนวนครั้งที่ ISR ถูกเรียก (ไว้โชว์ตอนจบ)


def sensor_isr(t, reading):
    """ISR (Interrupt Service Routine): ถูกเรียกเมื่อเซ็นเซอร์วัดเสร็จ (data-ready interrupt)
    กติกาของ ISR: ต้องสั้นและเร็ว ห้าม print / ส่งอีเมล / คำนวณหนัก
    จึงทำแค่ 'เก็บข้อมูลลงคิว' แล้วปล่อยให้ main loop ทำงานหนักทีหลัง (deferred processing)
    """
    global isr_count
    isr_count += 1
    event_q.put_nowait((t, reading))


class SensorHardware(threading.Thread):
    """จำลองฮาร์ดแวร์เซ็นเซอร์: ทุกคาบเวลาจะวัดค่าแล้วยิง interrupt เข้า sensor_isr()
    (ในบอร์ดจริงส่วนนี้คือชิปเซ็นเซอร์/timer ไม่ใช่โค้ดของเรา)"""

    def __init__(self, sim, realtime):
        super().__init__(daemon=True)
        self.sim = sim
        self.realtime = realtime

    def run(self):
        for t in range(SIM_DURATION):
            if self.realtime:
                time.sleep(1)               # คาบเวลาการวัดของฮาร์ดแวร์ (1 วินาที)
            reading = self.sim.step(t)      # เซ็นเซอร์วัดค่าเสร็จ
            sensor_isr(t, reading)          # -> ยิง interrupt
        event_q.put(None)                   # สัญญาณจบการจำลอง (ไม่ใช่ส่วนของ ISR)


# ---------- ลูปหลัก ----------
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--realtime", action="store_true")
    ap.add_argument("--send", action="store_true")
    ap.add_argument("--test-mail", action="store_true",
                    help="ส่งอีเมลทดสอบ 1 ฉบับแล้วจบ (ไว้เช็กว่าตั้งค่า SMTP ถูก)")
    args = ap.parse_args()

    if args.test_mail:
        sample = dict(body_t=38.6, bpm=172, suit_t=39.0, hum=90, ac_on=False)
        print("กำลังส่งอีเมลทดสอบ...")
        deliver(build_mail("ทดสอบ", ["นี่คืออีเมลทดสอบจากระบบ Mascot Monitor"],
                           sample, 0), True, Path("outbox"), 0)
        return

    sim = MascotSim()
    hw = SensorHardware(sim, args.realtime)
    outbox = Path("outbox")
    over_start = None
    last_alert = -10**9
    last_level_sent = "ปกติ"
    mail_count = 0

    print(f"{'เวลา':>6} {'ตัว':>5} {'bpm':>4} {'ชุด':>5} {'ชื้น':>4} แอร์  ระดับ")
    hw.start()   # เริ่ม "ฮาร์ดแวร์" ให้วัดค่าและยิง interrupt เข้ามา
    while True:
        item = event_q.get()    # หลับรอแบบ blocking จนกว่า ISR จะส่งข้อมูลมา (ไม่ใช่ busy polling)
        if item is None:        # ฮาร์ดแวร์จบการทำงาน
            break
        t, r = item             # ---- ตั้งแต่ตรงนี้คือ deferred processing ----
        level, reasons = evaluate(r)

        if t % 30 == 0:
            print(f"{t//60:>3}:{t%60:02d} {r['body_t']:>5} {r['bpm']:>4} "
                  f"{r['suit_t']:>5} {r['hum']:>4} {'ON ' if r['ac_on'] else 'OFF'}  {level}")

        if level != "ปกติ":
            if over_start is None:
                over_start = t
            sustained = t - over_start >= SUSTAIN_SEC
            cooled = t - last_alert >= COOLDOWN_SEC
            escalated = level == "อันตราย" and last_level_sent != "อันตราย"
            if sustained and (cooled or escalated):
                print(f"\n!! t={t}s แจ้งเตือนระดับ {level}: {', '.join(reasons)}")
                mail_count += 1
                deliver(build_mail(level, reasons, r, t), args.send, outbox, mail_count)
                last_alert, last_level_sent = t, level
        else:
            over_start = None
            if last_level_sent != "ปกติ":
                print(f"\n== t={t}s กลับมาปกติแล้ว")
                mail_count += 1
                deliver(build_mail("ปกติ", [], r, t), args.send, outbox, mail_count)
                last_level_sent = "ปกติ"

    hw.join()
    print(f"\nจบการจำลอง ISR ทำงาน {isr_count} ครั้ง ส่งอีเมลทั้งหมด {mail_count} ฉบับ")


if __name__ == "__main__":
    main()