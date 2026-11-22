# Workaround for SCons 4.11.1 bug where print_cmd_line receives SCons.Util._Null
# during ESP32-S3 elf2image (firmware.bin) generation.
Import("env")
import sys
import SCons.Action

def _safe_print_cmd_line(s, target, source, env):
    if isinstance(s, str):
        sys.stdout.write(s + "\n")

env["PRINT_CMD_LINE_FUNC"] = _safe_print_cmd_line
SCons.Action.print_cmd_line = _safe_print_cmd_line
