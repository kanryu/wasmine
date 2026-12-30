import subprocess
import sys


def main(executable, module):
    commands = """b debug_struct.c:9
r
c
bt
info locals
p point.x
x/8xb 0xfff8
q
"""
    result = subprocess.run(
        [
            sys.executable,
            "tools/wasmine_dbg.py",
            executable,
            module,
            "--entry",
            "struct_answer",
            "--source-root",
            "tests/fixtures",
        ],
        input=commands,
        text=True,
        capture_output=True,
        check=False,
    )
    assert result.returncode == 0, result.stderr + result.stdout
    assert "Breakpoint set at debug_struct.c:9" in result.stdout
    assert "#0 struct_answer" in result.stdout
    assert "point = {...} (Point)" in result.stdout
    assert "x = 3 (int)" in result.stdout
    assert "y = 4 (int)" in result.stdout
    assert "point.x = 3" in result.stdout
    assert "x = 3 (int) [memory=0xfff8]" in result.stdout
    assert "y = 4 (int) [memory=0xfffc]" in result.stdout
    assert "0x0000fff8: 03 00 00 00 04 00 00 00" in result.stdout


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
