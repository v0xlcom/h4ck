// OpenCode V2 plugin for the Voice window of h4ck. voice/connect.py links it into ~/.config/opencode/plugins.
// It runs in OpenCode's background service, which serves every terminal, so it cannot tell whether a session is in h4ck.

import { spawn } from "node:child_process"
import { realpathSync } from "node:fs"
import { dirname, join } from "node:path"
import { fileURLToPath } from "node:url"

const HOOK = join(dirname(realpathSync(fileURLToPath(import.meta.url))), "build", "h4ck-voice-hook")

// "prompt" returns the rule for the model, or nothing while the window is closed. "stop" passes the spoken line on.
function hook(mode, input, sessionID) {
  return new Promise((resolve) => {
    const child = spawn(HOOK, [mode], { env: { ...process.env, H4CK_SESSION: sessionID }, stdio: ["pipe", "pipe", "ignore"] })
    const timer = setTimeout(() => child.kill(), 2000)
    let out = ""
    child.stdout.on("data", (data) => (out += data))
    child.stdin.on("error", () => {})
    child.on("error", () => resolve(""))
    child.on("close", () => {
      clearTimeout(timer)
      resolve(out.trim())
    })
    child.stdin.end(JSON.stringify(input))
  })
}

export default {
  id: "h4ck.voice",
  async setup(ctx) {
    const isSubagent = async (sessionID) => Boolean((await ctx.session.get({ sessionID })).parentID)

    // Sessions whose request was answered by reading the last answer aloud.
    const reading = new Set()
    const rules = new Map() // What the hook said about the prompt of a session.

    // OpenCode cannot hold a prompt back, so the model only confirms it.
    await ctx.session.hook("prompt", async (event) => {
      try {
        reading.delete(event.sessionID)
        const reply = await hook("prompt", { prompt: event.prompt.text }, event.sessionID)
        if (reply.startsWith("{")) reading.add(event.sessionID)
        else rules.set(event.sessionID, reply)
      } catch {}
    })

    // A failing hook would fail the answer, so nothing may be thrown.
    await ctx.session.hook("context", async (event) => {
      try {
        if (reading.has(event.sessionID)) {
          // Without the conversation: a small model would repeat the whole answer.
          const last = event.messages.findLast((message) => message.role === "user")
          const only = Object.assign(Object.create(Object.getPrototypeOf(last)), last)
          only.content = [{ type: "text", text: "Reply with exactly this and nothing else: Reading the last answer aloud." }]
          event.messages = [only]
          event.system = []
          event.tools = {}
          return
        }
        const rule = rules.get(event.sessionID) ?? (await hook("prompt", {}, event.sessionID))
        if (rule && !(await isSubagent(event.sessionID))) event.system.push({ type: "text", text: rule })
      } catch {}
    })

    await ctx.session.hook("experimental.idle", async (event) => {
      try {
        if (reading.delete(event.sessionID) || (await isSubagent(event.sessionID))) return
        const messages = await ctx.session.context({ sessionID: event.sessionID })
        const answer = messages.findLast((message) => message.type === "assistant")
        const text = (answer?.content ?? []).filter((part) => part.type === "text").map((part) => part.text).join("\n")
        await hook("stop", { last_assistant_message: text }, event.sessionID)
      } catch {}
    })
  },
}
