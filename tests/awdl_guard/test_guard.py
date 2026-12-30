"""Run the compiled-in watcher against a private fake interface, never as root."""
import ast
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

HEADER = (Path(__file__).resolve().parents[2] / "app/backend/awdlguard.h").read_text()
WATCHER = HEADER.split('R"SH(')[1].split(')SH"')[0]


class GuardTests(unittest.TestCase):
    def simulate(self, initial="UP", external=False, terminate=False, wake=False):
        with tempfile.TemporaryDirectory() as directory:
            script = WATCHER.replace("/var/run/", "./").replace("/Library/", "./Library/")
            script = script.replace("/sbin/ifconfig", "interface_stub")
            script = script.replace("/bin/launchctl", "true" if external else "false")
            script = script.replace("/bin/ps", "owner_stub").replace("/bin/sleep", "tick")
            script = script.replace("/usr/bin/logger", "echo")
            self.assertNotIn("ifconfig", script)
            self.assertNotIn("/var/run/", script)
            prefix = """
interface_stub() {
    case "$2" in
        down|up) echo "$2" >> transitions; echo "$2" > flags ;;
        *) echo "flags=123<$(cat flags),MULTICAST>" ;;
    esac
}
owner_stub() {
    if [ -e exited ]; then return 1; fi
    echo "original process"
}
tick() {
    if [ "$terminate" = 1 ]; then kill -TERM $$; fi
    if [ "$wake" = 1 ]; then echo UP > flags; wake=0; else touch exited; fi
}
"""
            folder = Path(directory)
            (folder / "flags").write_text(initial)
            (folder / "transitions").touch()
            subprocess.run(["/bin/sh", "-c", prefix + script, "guard", "123"],
                           cwd=folder, check=True, timeout=5,
                           env={"PATH": "/bin:/usr/bin", "terminate": str(int(terminate)),
                                "wake": str(int(wake))})
            self.assertFalse((folder / "moonlight-qt-awdl.guard").exists())
            return (folder / "transitions").read_text().splitlines()

    def test_exit_or_crash(self):
        self.assertEqual(self.simulate(), ["down", "up"])

    def test_already_down(self):
        self.assertEqual(self.simulate(initial="DOWN"), [])

    def test_existing_daemon(self):
        self.assertEqual(self.simulate(external=True), [])

    def test_watcher_terminated(self):
        self.assertEqual(self.simulate(terminate=True), ["down", "up"])

    def test_reactivation(self):
        self.assertEqual(self.simulate(wake=True), ["down", "down", "up"])

    @unittest.skipUnless(Path("/usr/bin/osacompile").exists(), "requires macOS")
    def test_compile_only(self):
        source = HEADER.split("const QString script =")[1].split(");")[0]
        script = "".join(ast.literal_eval(s) for s in re.findall(r'"(?:\\.|[^"\\])*"', source))
        with tempfile.TemporaryDirectory() as directory:
            subprocess.run(["/usr/bin/osacompile", "-o", directory + "/guard.scpt",
                            "-e", script], check=True)


if __name__ == "__main__":
    unittest.main()
