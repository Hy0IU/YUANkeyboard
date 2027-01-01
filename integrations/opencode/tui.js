import { createConnection } from "node:net"
import { homedir } from "node:os"
import { join } from "node:path"

const sessionID = value => typeof value === "string" && /^ses_[\w.-]{1,73}$/.test(value)
const eventID = value => typeof value === "string" && /^[\w.-]{1,80}$/.test(value) && value !== "all"
const heartbeatMs = 8000
const endings = new Map([
  ["session.execution.succeeded", "done"],
  ["session.execution.failed", "error"],
  ["session.execution.interrupted", "cancel"],
  ["session.deleted", "cancel"],
])

function transport() {
  const path = join(process.env.YK_HOME || join(homedir(), "Library/Application Support/YUANkeyboard"), "yk.sock")
  let queue = Promise.resolve()
  return command => {
    // Preserve the order of events for each terminal. A missing keyboard
    // service never blocks OpenCode, and old verdicts are not replayed.
    queue = queue.then(() => new Promise(resolve => {
      const socket = createConnection(path)
      socket.once("connect", () => socket.write(command + "\n"))
      socket.once("error", () => socket.destroy())
      socket.once("timeout", () => socket.destroy())
      socket.once("close", resolve)
      socket.setTimeout(350)
      socket.resume()
    })).catch(() => {})
  }
}

export default {
  id: "yuankeyboard.tui",
  setup(context) {
    if (!context.data?.listen || !context.data.session?.status) return
    const send = transport()
    const active = new Map()
    const sessions = context.data.session

    function publish(id, task) {
      const state = task.pending.size ? "waiting" : task.running ? "running" : "cancel"
      if (state !== task.sent) {
        send(`opencode-event ${id} ${state}${task.turn ? " " + task.turn : ""}`)
        task.sent = state
      }
      if (state === "cancel") active.delete(id)
    }

    function taskFor(id) {
      let task = active.get(id)
      if (!task) {
        if (active.size >= 96) return
        task = { running: false, turn: "", pending: new Set(), sent: "" }
        active.set(id, task)
      }
      return task
    }

    function observe({ details } = {}) {
      const data = details?.data
      const type = details?.type
      if (type === "server.connected") {
        for (const task of active.values()) task.sent = ""
        return
      }
      if (!data) return
      if (type === "permission.replied" || type === "form.replied" || type === "form.cancelled") {
        const request = type === "permission.replied" ? data.requestID : data.id
        for (const [id, task] of active) {
          if (task.pending.delete(request)) publish(id, task)
        }
        return
      }
      const id = type === "form.created" ? data.form?.sessionID : data.sessionID
      if (!sessionID(id)) return
      const parent = sessions.get?.(id)?.parentID
      const root = sessions.root?.(id) || parent || id
      const nested = root !== id

      if (type === "session.execution.started") {
        if (nested) return
        const task = taskFor(id)
        if (!task) return
        task.running = true
        task.turn = eventID(details.id) ? details.id : ""
        task.sent = ""
        publish(id, task)
      } else if (endings.has(type)) {
        if (nested) return
        const task = active.get(id)
        if (!task) return
        const verdict = task.running ? endings.get(type) : "cancel"
        send(`opencode-event ${id} ${verdict}${task.turn ? " " + task.turn : ""}`)
        active.delete(id)
      } else if (type === "permission.asked" || type === "form.created") {
        const request = type === "form.created" ? data.form?.id : data.id
        if (!eventID(request) || !sessionID(root)) return
        const task = nested ? active.get(root) : taskFor(id)
        if (!task) return
        task.pending.add(request)
        publish(root, task)
      }
    }

    const unsubscribe = context.data.listen(observe)
    const heartbeat = () => {
      send("opencode-heartbeat")
      for (const [id, task] of active) {
        // The same active state also restores the light if yk-core restarted.
        task.sent = ""
        publish(id, task)
      }
    }
    heartbeat()
    const timer = setInterval(heartbeat, heartbeatMs)
    timer.unref?.()
    return () => {
      clearInterval(timer)
      unsubscribe()
    }
  },
}
