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

// Small models lose the rule of the system prompt behind long search results, write "Done." or copy the line of an
// earlier answer. So the rule is repeated at the prompt, earlier lines are hidden, and a missing line is asked for.
const NOTE = "\u266A"
// The rule of the hook names the language of the prompt.
const languageOf = (rule) =>
  rule?.includes("Write it in German, ") ? "German" : rule?.includes("Write it in English, ") ? "English" : "German if the user writes German, otherwise English"
const reminder = (rule) =>
  `\n\n(Voice rule, do not mention it: after your complete answer, add an empty line and one last line that starts with ${NOTE} and ` +
  `tells the main fact of this answer in one short sentence. Its language: ${languageOf(rule)}. Never write only that you are done.)`

// The rule that asks for the summary (kRule in hook.cpp), not the ones for "Say" and "Write".
const wantsAll = (rule) => rule?.includes("reads your complete final answer") ?? false
const wantsSummary = (rule) => rule?.includes("End your final answer with") ?? false

// The answer without its summary line, and that line. As in spoken.h, the sign may stand anywhere in the last line.
function split(text) {
  const lines = text.trimEnd().split("\n")
  const at = lines.findLastIndex((line, i) => (i === lines.length - 1 ? line.includes(NOTE) : /^[ \t>*_-]*\u266A/.test(line)))
  if (at < 0) return { answer: text.trimEnd(), line: "" }
  const sign = lines[at].indexOf(NOTE)
  const before = lines[at].slice(0, sign).replace(/^[ \t>*_-]+$/, "")
  const answer = [...lines.slice(0, at), before, ...lines.slice(at + 1)].join("\n").trimEnd()
  return { answer, line: lines[at].slice(sign + 1).replace(/[*_`]/g, "").trim() }
}

// "Done.", "All done.", "Ready for the next request": nothing about the answer.
function saysNothing(line) {
  const words = line.match(/[\p{L}\p{N}]+/gu) ?? []
  return words.length < 3 || (words.length < 8 && /^(all |i am |i'm |it is |it's )?(done|finished|complete|completed|ready)\b/i.test(line))
}

const withoutEmoji = (text) => text.replace(/[\p{Extended_Pictographic}\u200D\uFE0F]+\s*/gu, "").trim()

// How much of a text that is still being written can be read: up to the last line or sentence end outside of code.
function finished(text) {
  let code = false
  let end = 0
  let at = 0
  for (const line of text.split("\n")) {
    const next = at + line.length + 1
    if (/^[ \t>]*(```|~~~)/.test(line)) code = !code
    if (next <= text.length) {
      if (!code) end = next
    } else if (!code && !/^\s*[|`~]/.test(line)) {
      // Not after a single letter or a number, such as "z. B." and "1.".
      for (const match of line.matchAll(/[\p{L})"'*%]{2}[.!?]["')*_]*\s+/gu)) end = at + match.index + match[0].length
    }
    at = next
  }
  return end
}

function copy(message, content) {
  return Object.assign(Object.create(Object.getPrototypeOf(message)), message, { content })
}

export default {
  id: "h4ck.voice",
  async setup(ctx) {
    const isSubagent = async (sessionID) => Boolean((await ctx.session.get({ sessionID })).parentID)

    // Sessions whose request was answered by reading the last answer aloud.
    const reading = new Set()
    const rules = new Map() // What the hook said about the prompt of a session.
    const asking = new Map() // Sessions with a request for a missing summary, and its prompt.
    const turns = new Map() // Counts the prompts of a session: a late summary must not speak over a newer answer.

    // Answers that are read while they are written: the parts by message, and what was sent to the voice.
    const streams = new Map()
    function send(sessionID, stream, text) {
      if (!text.trim()) return
      const part = stream.begun ? "0" : "1"
      stream.begun = true
      stream.sent = stream.sent.then(() => hook("more", { part, text }, sessionID)) // One after the other.
    }
    async function listen() {
      const types = ["session.text.delta", "session.text.ended", "session.execution.interrupted", "session.execution.failed"]
      for await (const event of ctx.event.subscribe({ types })) {
        const data = event.data ?? event.properties
        const stream = streams.get(data?.sessionID)
        if (!stream) continue
        if (event.type.startsWith("session.execution")) {
          streams.delete(data.sessionID)
          if (stream.begun) stream.sent.then(() => hook("more", { part: "x", text: "" }, data.sessionID))
          continue
        }
        const key = `${data.assistantMessageID}/${data.ordinal}`
        const part = stream.parts.get(key) ?? { text: "", read: 0 }
        stream.parts.set(key, part)
        const ended = event.type === "session.text.ended"
        part.text = ended ? data.text : part.text + data.delta
        part.ended = ended
        const end = ended ? part.text.length : finished(part.text)
        if (end > part.read) {
          send(data.sessionID, stream, part.text.slice(part.read, end))
          part.read = end
        }
      }
    }
    listen().catch(() => {}) // Then answers are read after they are complete, as before.

    // One more short request, outside the conversation.
    async function summarize(sessionID, answer) {
      const turn = turns.get(sessionID)
      // The end holds the conclusion, the start the topic.
      const part = answer.length > 6000 ? answer.slice(0, 3000) + "\n...\n" + answer.slice(-3000) : answer
      const prompt =
        "Tell the main fact of the text below in one short sentence of at most 25 words, in plain spoken words without " +
        `Markdown, links or symbols. Reply with only that sentence. Its language: ${languageOf(rules.get(sessionID))}.\n\n<text>\n${part}\n</text>`
      asking.set(sessionID, prompt)
      let result
      try {
        result = await ctx.session.generate({ sessionID, prompt })
      } finally {
        if (asking.get(sessionID) === prompt) asking.delete(sessionID)
      }
      const reply = (result?.text ?? result?.data?.text ?? "").replaceAll(NOTE, "")
      const line = withoutEmoji(reply.trim().split("\n").at(-1))
      if (line && turns.get(sessionID) === turn) await hook("stop", { last_assistant_message: `${NOTE} ${line}` }, sessionID)
    }

    // OpenCode cannot hold a prompt back, so the model only confirms it.
    await ctx.session.hook("prompt", async (event) => {
      try {
        reading.delete(event.sessionID)
        rules.delete(event.sessionID)
        streams.delete(event.sessionID)
        if (await isSubagent(event.sessionID)) return
        turns.set(event.sessionID, (turns.get(event.sessionID) ?? 0) + 1)
        const reply = await hook("prompt", { prompt: event.prompt.text }, event.sessionID)
        if (reply.startsWith("{")) reading.add(event.sessionID)
        else rules.set(event.sessionID, reply)
        if (wantsAll(reply)) streams.set(event.sessionID, { parts: new Map(), begun: false, sent: Promise.resolve() })
      } catch {}
    })

    // The lock of "Read ...", "Say ..." and "Write ...". Here an error is wanted: it refuses the tool, and the model reads it.
    // Agents have a session of their own, so the ones above it are asked, too.
    await ctx.tool.hook("execute.before", async (event) => {
      let sessionID = event.sessionID
      for (let i = 0; sessionID && i < 5; i++) {
        const reply = await hook("tool", { tool_name: event.tool, tool_input: event.input }, sessionID)
        if (reply) throw new Error(JSON.parse(reply).hookSpecificOutput.permissionDecisionReason)
        sessionID = (await ctx.session.get({ sessionID }).catch(() => undefined))?.parentID
      }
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
        if (!rule || (await isSubagent(event.sessionID))) return
        rules.set(event.sessionID, rule)
        event.system.push({ type: "text", text: rule })
        const last = event.messages.findLastIndex((message) => message.role === "user")
        event.messages = event.messages.map((message, i) => {
          if (!Array.isArray(message.content)) return message
          if (i === last && wantsSummary(rule)) return copy(message, [...message.content, { type: "text", text: reminder(rule) }])
          if (message.role !== "assistant" || !message.content.some((part) => part.type === "text" && part.text.includes(NOTE))) return message
          return copy(message, message.content.map((part) => (part.type === "text" ? { ...part, text: split(part.text).answer || "..." } : part)))
        })
      } catch {}
    })

    // The request for a missing summary: only the text to sum up, without the conversation and tools.
    await ctx.session.hook("generate", async (event) => {
      if (!asking.has(event.sessionID)) return
      event.messages = event.messages.slice(-1)
      event.system = []
      event.tools = {}
    })

    // A small local model thinks for half a minute about one sentence. Other servers may refuse the unknown field.
    await ctx.session.hook("http.request", async (event) => {
      try {
        if (event.kind !== "generate" || !asking.has(event.sessionID)) return
        if (!["127.0.0.1", "localhost", "[::1]"].includes(new URL(event.request.url).hostname)) return
        const body = await event.request.clone().json()
        body.chat_template_kwargs = { ...body.chat_template_kwargs, enable_thinking: false }
        const headers = new Headers(event.request.headers)
        headers.delete("content-length")
        event.request = new Request(event.request.url, { method: "POST", headers, body: JSON.stringify(body), signal: event.request.signal })
      } catch {}
    })

    await ctx.session.hook("experimental.idle", async (event) => {
      try {
        if (reading.delete(event.sessionID) || (await isSubagent(event.sessionID))) return
        const messages = await ctx.session.context({ sessionID: event.sessionID })
        const answer = messages.findLast((message) => message.type === "assistant")
        const text = (answer?.content ?? []).filter((part) => part.type === "text").map((part) => part.text).join("\n")
        const stream = streams.get(event.sessionID)
        if (stream) {
          // The events can be a little behind.
          for (let i = 0; i < 25 && ![...stream.parts.values()].some((part) => part.ended && text.endsWith(part.text)); i++)
            await new Promise((resolve) => setTimeout(resolve, 20))
          streams.delete(event.sessionID)
          await stream.sent
        }
        const { answer: body, line } = split(text)
        if (!wantsSummary(rules.get(event.sessionID)) || !body || !saysNothing(line)) {
          await hook("stop", { last_assistant_message: text }, event.sessionID)
          return
        }
        // A short answer is its own summary.
        if (body.length <= 160 && !/[\n`|]/.test(body)) {
          await hook("stop", { last_assistant_message: `${body}\n\n${NOTE} ${withoutEmoji(body)}` }, event.sessionID)
          return
        }
        await hook("stop", { last_assistant_message: body }, event.sessionID) // Kept for "Read the whole answer".
        summarize(event.sessionID, body).catch(() => {}) // Not awaited: the session would stay busy.
      } catch {}
    })
  },
}
