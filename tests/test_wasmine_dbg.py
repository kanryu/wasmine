import re
import subprocess
import sys


def main(executable, module):
    def run_cli(commands):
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
        return result.stdout

    first_run = run_cli("""b debug_struct.c:9
r
c
bt
info locals
p point.x
q
""")
    match = re.search(r"x = 3 \(int\) \[memory=(0x[0-9a-fA-F]+)\]",
                      first_run)
    assert match, first_run
    memory_reference = match.group(1)
    assert "Breakpoint set at debug_struct.c:9" in first_run
    assert "#0 struct_answer" in first_run
    assert "point = {...} (Point)" in first_run
    assert "y = 4 (int)" in first_run
    assert "point.x = 3" in first_run

    second_run = run_cli(f"""b debug_struct.c:9
r
c
info locals
x/8xb {memory_reference}
q
""")
    assert re.search(
        rf"0x[0-9a-fA-F]+: 03 00 00 00 04 00 00 00", second_run
    ), second_run


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
