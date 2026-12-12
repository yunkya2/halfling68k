#!/usr/bin/env python3
"""Halfling68k end-to-end test in headless ix68k via its MCP server.

Boots a copy of halfling68k.xdf on FD0 (no Human68k), a scratch copy of
human302.xdf on FD1, and drives the shell with paste_text, checking
the text output of each command.
"""
import json, os, queue, shutil, subprocess, sys, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
TEST_A = os.path.join(HERE, "test_a.xdf")
TEST_B = os.path.join(HERE, "test_b.xdf")

shutil.copy(os.path.join(HERE, "halfling68k.xdf"), TEST_A)
shutil.copy(os.path.expanduser("~/workspace/x68k-dev/human302.xdf"), TEST_B)

subprocess.run([os.path.expanduser("~/workspace/ix68k/start-ix68k.sh")],
               check=False)
for _ in range(30):
    if os.path.exists("/tmp/ix68k_mcp.sock"):
        break
    time.sleep(0.5)

env = dict(os.environ)
env["PATH"] = os.path.expanduser("~/.local/bin") + ":" + env["PATH"]
proc = subprocess.Popen(
    ["uv", "run", "--project", "tools-host/mcp",
     "tools-host/mcp/ix68k_mcp_server.py"],
    cwd=os.path.expanduser("~/workspace/ix68k"),
    stdin=subprocess.PIPE, stdout=subprocess.PIPE,
    stderr=subprocess.DEVNULL, env=env, text=True, bufsize=1)

q = queue.Queue()
threading.Thread(target=lambda: [q.put(l) for l in proc.stdout],
                 daemon=True).start()

_id = [0]
def call(name, args, timeout=90):
    _id[0] += 1
    i = _id[0]
    proc.stdin.write(json.dumps(
        {"jsonrpc": "2.0", "id": i, "method": "tools/call",
         "params": {"name": name, "arguments": args}}) + "\n")
    proc.stdin.flush()
    end = time.time() + timeout
    while time.time() < end:
        try:
            line = q.get(timeout=max(0.1, end - time.time()))
        except queue.Empty:
            break
        msg = json.loads(line)
        if msg.get("id") == i:
            r = msg.get("result", {})
            texts = [c.get("text", "") for c in r.get("content", [])
                     if c.get("type") == "text"]
            return ("ERR " if r.get("isError") else "") + "\n".join(texts)
    return "(timeout)"

proc.stdin.write(json.dumps(
    {"jsonrpc": "2.0", "id": 100, "method": "initialize",
     "params": {"protocolVersion": "2024-11-05", "capabilities": {},
                "clientInfo": {"name": "halfling68k-test", "version": "0.1"}}}) + "\n")
proc.stdin.flush()
time.sleep(2)
while not q.empty():
    q.get()
proc.stdin.write(json.dumps({"jsonrpc": "2.0",
                             "method": "notifications/initialized"}) + "\n")
proc.stdin.flush()

passed, failed = [], []
def check(name, cond, detail=""):
    (passed if cond else failed).append(name)
    print(("PASS " if cond else "FAIL ") + name +
          ("" if cond else f"  [{detail[:300]}]"), flush=True)

def wait(pattern, timeout_s=75, regex=False):
    """wait_for with retries; returns matched text or ''."""
    end = time.time() + timeout_s
    while time.time() < end:
        r = call("wait_for", {"pattern": pattern, "regex": regex,
                              "timeout_ms": 25000, "max_chars": 8000},
                 timeout=40)
        try:
            d = json.loads(r)
        except Exception:
            print("wait_for raw:", r[:200], flush=True)
            return ""
        if d.get("matched"):
            return d.get("text", "")
    return ""

PROMPT = r"[AB]:\\[^>\r\n]*> "
def run(cmd, expect=None, timeout_s=75):
    """Paste a command line, wait for the next prompt, return output
    (echo line stripped)."""
    call("paste_text", {"text": cmd + "\n"}, timeout=30)
    out = wait(PROMPT, timeout_s, regex=True)
    if not out:
        check(f"cmd {cmd!r} prompt", False, "no prompt")
        return ""
    lines = out.split("\n", 1)
    body = lines[1] if len(lines) > 1 else ""
    if expect is not None:
        check(f"cmd {cmd!r} -> {expect!r}", expect in body, body)
    return body

def run_prompt(cmd, prompt_text, answer, expect=None, timeout_s=75):
    """Command that asks a question first (e.g. y/n)."""
    call("paste_text", {"text": cmd + "\n"}, timeout=30)
    out = wait(prompt_text, timeout_s)
    check(f"cmd {cmd!r} asks {prompt_text!r}", bool(out), out)
    call("paste_text", {"text": answer + "\n"}, timeout=30)
    out = wait(PROMPT, timeout_s, regex=True)
    if expect is not None:
        check(f"cmd {cmd!r} -> {expect!r}", expect in out, out)
    return out

# --- set up disks and boot ---
print(call("disk", {"action": "eject", "media": "fd", "index": 0})[:100])
print(call("disk", {"action": "eject", "media": "fd", "index": 1})[:100])
print(call("disk", {"action": "insert", "media": "fd", "index": 0,
                    "path": TEST_A})[:100])
print(call("disk", {"action": "insert", "media": "fd", "index": 1,
                    "path": TEST_B})[:100])
print(call("reset", {"force_fd0": True})[:100])

out = wait("Halfling68k version", timeout_s=120)
check("boot banner", bool(out), out)
out = wait(PROMPT, timeout_s=60, regex=True)
check("boot prompt A:\\>", "A:\\>" in out, out)

# --- basic commands ---
body = run("DIR", "BIGFILE.DAT")
check("DIR shows README/HELLO/DOCS/free",
      all(s in body for s in
          ["README.TXT", "HELLO.TXT", "DOCS", "<DIR>", "KB free",
           "Volume in drive A: HALFLING"]), body)
run("TYPE HELLO.TXT", "Hello from Halfling68k")
run("CD DOCS")
body = run("DIR", "NOTES.TXT")
run("TYPE NOTES.TXT", "subdirectory")
run("CD ..")
run("COPY HELLO.TXT COPY1.TXT", "95 bytes")
run("DIR COPY1.TXT", "1 file(s)")
run("COPY BIGFILE.DAT BIG2.DAT", "30000 bytes", timeout_s=120)
run("DEL BIG2.DAT", "Deleted")
run("MKDIR TESTDIR")
run("COPY HELLO.TXT TESTDIR", "TESTDIR/HELLO.TXT")
run("DIR TESTDIR", "HELLO.TXT")
run("DEL TESTDIR/HELLO.TXT", "Deleted")
body = run("RMDIR TESTDIR")
check("RMDIR no error", "Error" not in body, body)

# TYPE with --More-- pause, quit with q
call("paste_text", {"text": "TYPE BIGFILE.DAT\n"}, timeout=30)
out = wait("--More--", timeout_s=90)
check("TYPE --More-- pause", bool(out), out[-200:])
call("paste_text", {"text": "q"}, timeout=30)
out = wait(PROMPT, timeout_s=60, regex=True)
check("TYPE quit returns to prompt", bool(out), out[-200:])

# --- drive B: (Human68k disk) ---
body = run("DIR B:", "COMMAND.X")
check("DIR B: shows HUMAN.SYS", "HUMAN.SYS" in body, body)
run("COPY B:/CONFIG.SYS CONFIG.BAK", "468 bytes")
body = run("TYPE CONFIG.BAK")
check("TYPE CONFIG.BAK no error", "Error" not in body, body)

# --- wildcards ---
run("MKDIR TXTBAK")
run("COPY *.TXT TXTBAK", "4 file(s) copied", timeout_s=120)
run_prompt("DEL TXTBAK/*.TXT", "(y/n)", "y", "4 file(s) deleted")
run("RMDIR TXTBAK")

# --- rename / delete / misc ---
run("REN COPY1.TXT RENAMED.TXT")
run("DIR RENAMED.TXT", "1 file(s)")
run("DEL RENAMED.TXT", "Deleted")
run("DEL CONFIG.BAK", "Deleted")
run("FREE", "KB free /")
body = run("DATE")
import re
check("DATE format", bool(re.search(r"\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}",
                                    body)), body)
run("VER", "Halfling68k version")
run("HELP", "Commands:")

# --- DOS _EXEC: run sample .X program ---
run("RUN HELLO.X world", "arg1=world", timeout_s=60)
run("HELLO again", "arg1=again", timeout_s=60)

# --- overwrite prompt: answer n, README must stay intact ---
run_prompt("COPY HELLO.TXT README.TXT", "(y/n)", "n")
run("TYPE README.TXT", "standalone FAT OS")

# --- format B: and use it ---
run_prompt("FORMAT B:", "(y/n)", "y", "Format complete", timeout_s=120)
run("DIR B:", "0 file(s)")
run("COPY HELLO.TXT B:", "95 bytes")
body = run("DIR B:", "1 file(s)")
check("DIR B: after format shows HELLO.TXT", "HELLO.TXT" in body, body)
call("paste_text", {"text": "B:\n"}, timeout=30)
out = wait(PROMPT, timeout_s=60, regex=True)
check("switch to B: prompt", "B:\\>" in out, out)
run("DIR", "HELLO.TXT")
call("paste_text", {"text": "A:\n"}, timeout=30)
out = wait(PROMPT, timeout_s=60, regex=True)
check("switch back to A: prompt", "A:\\>" in out, out)

# --- screenshot + restore ---
print(call("screenshot", {"output_path": os.path.join(HERE, "shot.png")})[:200])
call("disk", {"action": "eject", "media": "fd", "index": 0})
call("disk", {"action": "eject", "media": "fd", "index": 1})
print(call("disk", {"action": "insert", "media": "fd", "index": 0,
                    "path": os.path.expanduser(
                        "~/workspace/ix68k/disk/HFSNET.XDF")})[:100])

proc.terminate()
print(f"\n{len(passed)} passed, {len(failed)} failed")
if failed:
    print("FAILED:", failed)
    sys.exit(1)
