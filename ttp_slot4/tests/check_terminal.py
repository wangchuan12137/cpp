"""在临时目录重编译，检查 VS Code 的参数、摘要及异常结果。需要 Python 3 和 gcc。"""

import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent


def check(work):
    exe = work / "main.exe"

    def build(*defines):
        subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", *defines,
                        str(ROOT / "main.c"), "-o", str(exe)], check=True)

    def run(*args, success=True):
        p = subprocess.run([str(exe), *args], capture_output=True, cwd=work,
                           encoding="utf-8")
        assert (p.returncode == 0) == success, (args, p.stdout, p.stderr)
        return p.stdout

    task = json.loads((ROOT / ".vscode/tasks.json").read_text(encoding="utf-8"))["tasks"][0]
    configs = json.loads((ROOT / ".vscode/launch.json").read_text(encoding="utf-8"))
    build()
    for launch in configs["configurations"]:
        assert launch["preLaunchTask"] == task["label"] and not launch["externalConsole"]
        assert launch["cwd"] == task["options"]["cwd"]
        assert launch["program"] == task["args"][task["args"].index("-o")+1]
        args = launch["args"]
        text = run(*args)
        base = "batch" if "--batch" in args else "single"
        for suffix in (".csv", "_atomic.csv", "_report.md", ".log"):
            assert base + suffix in text and (work / (base + suffix)).stat().st_size
        assert "25/25" in text and "valid_runs" in text and "0 连续到 15" in text
        assert "PARTIAL 0" in text if "--no-inject" in args else "PARTIAL 32" in text
        if base == "batch":
            assert "PASS 1950，FAIL 0，NO_CHANGE 125，NO_DATA 0" in text

    assert "usage.txt" in run("--help")
    assert "selftest.log" in run("--self-test")
    assert "无法识别" in run("--invalid", success=False)
    build("-DTEST_CLUSTERS=5", "-DSTATE_CHANGE_TASKS=1")
    assert "首个异常组" in run()
    build("-DTEST_CLUSTERS=1")
    assert "25 组状态未变化" in run()
    build("-DTEST_CLUSTERS=1", "-DRX_PHASE_NS=16000000")
    assert "25 组无有效数据" in run()
    # 用同名目录模拟文件无法写入，防止输出虚假的成功结论。
    target = work / "single_atomic.csv"
    target.unlink()
    target.mkdir()
    text = run(success=False)
    assert "single_atomic.csv 失败" in text and "25/25" not in text


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O")
    with tempfile.TemporaryDirectory() as folder:
        check(Path(folder))
    print("PASS: launch settings, file summaries and verdicts")
