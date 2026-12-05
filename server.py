"""Runs the compiled C demos (whitelisted by name) and streams their JSON events to the browser."""
import asyncio, json, os
from fastapi import FastAPI, HTTPException
from fastapi.responses import FileResponse, StreamingResponse

BASE = os.path.dirname(os.path.abspath(__file__))
DEMOS = {"process", "file", "sync", "signal"}
app = FastAPI()


@app.get("/")
def index():
    return FileResponse(os.path.join(BASE, "index.html"))


@app.get("/run/{name}")
async def run(name: str):
    if name not in DEMOS:
        raise HTTPException(404, "unknown demo")

    async def stream():
        p = await asyncio.create_subprocess_exec(
            os.path.join(BASE, "demos"), name, stdout=asyncio.subprocess.PIPE)
        async for raw in p.stdout:
            text = raw.decode(errors="replace").strip()
            if not text:
                continue
            try:
                e = json.loads(text)
                out = text
                print(f"[{name}] PID {e['pid']:<6} PPID {e['ppid']:<6} {e['call']}({e['args']}) -> {e['ret']}", flush=True)
            except json.JSONDecodeError:
                out = json.dumps({"call": "stdout", "text": text})
                print(f"[{name}] program output: {text}", flush=True)
            yield f"data: {out}\n\n"
        await p.wait()
        print(f"[{name}] done\n", flush=True)
        yield "event: done\ndata: {}\n\n"

    return StreamingResponse(stream(), media_type="text/event-stream")
