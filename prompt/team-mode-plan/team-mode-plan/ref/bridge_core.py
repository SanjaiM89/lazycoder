"""Platform-independent chat logic. Adapters only call Router.handle and split()."""

LIMITS = {"telegram": 4096, "discord": 2000, "slack": 4000, "whatsapp": 4096}

HELP = ("Commands:\n/new <what to build>\n/projects\n/use <number>\n/status\n"
        "/approve\n/answer <text>\n/pause\n/resume\n/stop\n/help\n"
        "Any other message goes to the project head.")

CONFIRM = {"approve", "stop"}


def parse(text):
    text = text.strip()
    if not text.startswith("/"):
        return "chat", text
    head, _, rest = text.partition(" ")
    return head[1:].split("@")[0].lower(), rest.strip()


def split(text, platform):
    """Cut a long message into chunks, preferring line breaks."""
    limit, parts = LIMITS[platform], []
    while len(text) > limit:
        cut = text.rfind("\n", 0, limit + 1)
        if cut <= 0:
            cut = limit
        parts.append(text[:cut])
        text = text[cut:].lstrip("\n")
    if text:
        parts.append(text)
    return parts


def format_status(s):
    lines = [f"{s['name']}: {s['state']}",
             f"{s['done']}/{s['total']} tickets done, ${s['cost_usd']:.2f} spent"]
    lines += [f"{t['key']} {t['status']}: {t['title']} ({t['owner']})" for t in s["tickets"]]
    if s.get("needs_input"):
        lines.append(f"Needs you: {s['needs_input']}\nReply with /answer <text>")
    return "\n".join(lines)


class Router:
    def __init__(self, api):
        self.api = api          # api.call(method, params) -> dict
        self.pending = {}       # (platform, user) -> (command, project_id)

    def handle(self, platform, user_id, chat_id, text, is_direct):
        """Return the reply text, or None to stay silent."""
        if not is_direct:
            return None
        who = {"platform": platform, "user_id": str(user_id)}
        cmd, arg = parse(text)
        if cmd == "pair":
            ok = self.api.call("pair.claim", {**who, "chat_id": str(chat_id), "code": arg})["ok"]
            return "Linked. Send /help." if ok else "That code is wrong or expired."
        link = self.api.call("auth.check", who)
        if not link["ok"]:
            return None          # never answer strangers

        key, project = (platform, str(user_id)), link.get("current_project")
        waiting = self.pending.pop(key, None)
        if waiting and text.strip().lower() == "yes":
            name, pid = waiting
            method, params = (("project.approve", {"project_id": pid}) if name == "approve"
                              else ("project.control", {"project_id": pid, "action": "stop"}))
            self.api.call(method, params)
            return f"Done: {name}."

        if cmd == "help" or cmd == "start":
            return HELP
        if cmd == "new":
            if not arg:
                return "Write what to build after /new."
            p = self.api.call("project.create", {**who, "goal": arg})
            return f"Project {p['project_id']} created. The tech lead is planning it."
        if cmd == "projects":
            items = self.api.call("project.list", who)["projects"]
            return "\n".join(f"{p['id']}. {p['name']} ({p['state']})" for p in items) or "No projects yet."
        if cmd == "use":
            if not arg.isdigit():
                return "Use a project number from /projects."
            ok = self.api.call("project.select", {**who, "project_id": int(arg)})["ok"]
            return "Selected." if ok else "No project with that number."
        if project is None:
            return "Pick a project with /projects and /use, or start one with /new."
        if cmd == "status":
            return format_status(self.api.call("project.status", {"project_id": project}))
        if cmd in CONFIRM:
            self.pending[key] = (cmd, project)
            return f"Reply yes to {cmd} project {project}."
        if cmd in ("pause", "resume"):
            self.api.call("project.control", {"project_id": project, "action": cmd})
            return f"Done: {cmd}."
        if cmd == "answer":
            if not arg:
                return "Write your answer after /answer."
            self.api.call("question.answer", {"project_id": project, "text": arg})
            return "Answer sent to the team."
        if cmd == "chat":
            return self.api.call("head.chat", {"project_id": project, "text": arg})["reply"]
        return "Unknown command. Send /help."
