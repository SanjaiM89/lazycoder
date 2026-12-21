import unittest
from bridge_core import Router, parse, split


class FakeApi:
    def __init__(self, linked=True, project=1):
        self.linked, self.project, self.calls = linked, project, []

    def call(self, method, params):
        self.calls.append(method)
        if method == "auth.check":
            return {"ok": self.linked, "current_project": self.project}
        if method == "pair.claim":
            return {"ok": params["code"] == "123456"}
        return {"ok": True, "project_id": 7, "reply": "hi"}


class Tests(unittest.TestCase):
    def test_parse(self):
        self.assertEqual(parse("/status@my_bot"), ("status", ""))
        self.assertEqual(parse("/new a todo app"), ("new", "a todo app"))
        self.assertEqual(parse("hello"), ("chat", "hello"))

    def test_split(self):
        parts = split("a" * 1500 + "\n" + "b" * 1500, "discord")
        self.assertEqual([len(p) for p in parts], [1500, 1500])
        self.assertTrue(all(len(p) <= 2000 for p in split("x" * 5000, "discord")))

    def test_strangers_and_groups_get_nothing(self):
        api = FakeApi(linked=False)
        self.assertIsNone(Router(api).handle("telegram", 1, 1, "/new x", True))
        self.assertNotIn("project.create", api.calls)
        self.assertIsNone(Router(FakeApi()).handle("telegram", 1, 1, "/status", False))

    def test_stop_needs_yes(self):
        api = FakeApi()
        r = Router(api)
        r.handle("slack", "U1", "D1", "/stop", True)
        self.assertNotIn("project.control", api.calls)
        r.handle("slack", "U1", "D1", "yes", True)
        self.assertIn("project.control", api.calls)

    def test_other_reply_cancels(self):
        api = FakeApi()
        r = Router(api)
        for msg in ("/stop", "no", "yes"):
            r.handle("slack", "U1", "D1", msg, True)
        self.assertNotIn("project.control", api.calls)


if __name__ == "__main__":
    unittest.main()
