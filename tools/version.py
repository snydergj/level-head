from pathlib import Path
Import("env")  # noqa: F821
v = Path(env["PROJECT_DIR"], "VERSION").read_text().strip()  # noqa: F821
env.Append(CPPDEFINES=[("LH_VERSION", env.StringifyMacro(v))])  # noqa: F821
