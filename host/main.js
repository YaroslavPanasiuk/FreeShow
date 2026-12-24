// Test page for the engine: draws lyrics in a hidden window and hands the pictures over.
// electron host --engine=<fsengine.exe> --video=<file> [--at=x,y: a point on the screen] [--gpu=auto] [--stats=<file>] [--max-seconds=600] [--log=<file>]
const { app, BrowserWindow } = require("electron")
const { spawn } = require("node:child_process")
const net = require("node:net")
const fs = require("node:fs")
const path = require("node:path")

const option = (name, fallback) => (process.argv.find((a) => a.startsWith(`--${name}=`)) || `=${fallback}`).split("=").slice(1).join("=")
const WIDTH = 1920
const HEIGHT = 1080
const RELEASE_AFTER = 1000
const pipe = option("pipe", `fsengine-${process.pid}`)
const attach = process.argv.includes("--attach") // the engine is already running
const logFile = option("log", "")
const log = (...a) => {
    const line = `${new Date().toISOString()} ${a.join(" ")}`
    console.log(line)
    if (logFile) fs.appendFileSync(logFile, line + "\n")
}

// pixels, whatever the display scaling is
app.commandLine.appendSwitch("force-device-scale-factor", "1")
app.on("window-all-closed", () => {})

let link = null
let engine = null
let page = null
let closing = false
const held = new Map() // seq -> { texture, timer }
let seq = 0
let waiting = null

function release(id) {
    const h = held.get(id)
    if (!h) return
    held.delete(id)
    clearTimeout(h.timer)
    h.texture.release()
    if (waiting && link) {
        const t = waiting
        waiting = null
        sendText(t)
    }
}

function sendText(texture) {
    const info = texture.textureInfo
    const id = ++seq
    held.set(id, { texture, timer: setTimeout(() => (log("no answer for text", id), release(id)), RELEASE_AFTER) })
    link.write(JSON.stringify({ type: "text", output: "main", seq: id, handle: info.handle.ntHandle.readBigUInt64LE().toString(16), width: info.codedSize.width, height: info.codedSize.height }) + "\n")
}

function connect() {
    if (closing) return
    const socket = net.connect(`\\\\.\\pipe\\${pipe}`)
    let rest = ""
    socket.setEncoding("utf8")
    socket.on("connect", () => {
        log("connected")
        link = socket
        socket.write(JSON.stringify({ type: "hello", v: 2 }) + "\n")
        socket.write(JSON.stringify({ type: "outputs", outputs: [{ id: "main", at: option("at", "10,10").split(",").map(Number) }] }) + "\n")
        const video = option("video", "")
        socket.write(JSON.stringify({ type: "scene", output: "main", fill: [0, 0, 0], layers: video ? [{ id: 1, video: 1 }] : [], videos: video ? [{ id: 1, path: video }] : [] }) + "\n")
        page.webContents.invalidate() // a still page would send no picture
    })
    socket.on("data", (data) => {
        const lines = (rest + data).split("\n")
        rest = lines.pop()
        for (const line of lines) {
            const m = JSON.parse(line)
            if (m.type === "textDone") {
                if (m.error) log("text refused:", m.error)
                release(m.seq)
            } else log("engine:", line)
        }
    })
    socket.on("error", () => {})
    socket.on("close", () => {
        if (link === socket) log("disconnected")
        link = null
        for (const id of [...held.keys()]) release(id)
        setTimeout(connect, 100)
    })
}

function start() {
    const args = ["--at", option("at", "10,10"), "--pipe", pipe, "--gpu", option("gpu", "auto"), "--max-seconds", option("max-seconds", "600")]
    if (option("stats", "")) args.push("--stats", option("stats", ""))
    if (process.env.ENGINE_PICTURES) args.push("--pictures", process.env.ENGINE_PICTURES)
    engine = spawn(option("engine", path.join(__dirname, "../build/fsengine.exe")), args, { stdio: ["ignore", "pipe", "pipe"] })
    log("engine started", engine.pid)
    for (const s of [engine.stdout, engine.stderr]) s.on("data", (d) => log(String(d).trim()))
    engine.on("exit", (code) => {
        log("engine ended", code)
        if (code === 0 || closing) app.quit()
        else setTimeout(start, 200)
    })
}

app.whenReady().then(() => {
    page = new BrowserWindow({ width: WIDTH, height: HEIGHT, show: false, frame: false, transparent: true, backgroundColor: "#00000000", webPreferences: { offscreen: { useSharedTexture: true }, backgroundThrottling: false } })
    page.setBounds({ x: 0, y: 0, width: WIDTH, height: HEIGHT })
    page.webContents.setFrameRate(60)
    page.webContents.on("paint", (event) => {
        const texture = event.texture
        if (!texture) return log("the page gives no shared picture")
        if (!link) return texture.release()
        if (held.size < 2) return sendText(texture)
        if (waiting) waiting.release()
        waiting = texture
    })
    page.loadFile(path.join(__dirname, "text.html"))
    if (!attach) start()
    connect()
})
app.on("before-quit", () => (closing = true))
