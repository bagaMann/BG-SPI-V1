"""Release SDK foundation-command buffers independently of the application hook."""

from pathlib import Path
import sys

ORIGINAL = """    if (zcl_vars.hookFn && toAppFlg && inMsg.attrCmd) {
        zcl_vars.hookFn(&inMsg);
        ev_buf_free(inMsg.attrCmd);
    }"""
REPLACEMENT = """    if (toAppFlg && inMsg.attrCmd) {
        if (zcl_vars.hookFn)
            zcl_vars.hookFn(&inMsg);
        ev_buf_free(inMsg.attrCmd);
    }"""


def patch(source):
    if source.count(ORIGINAL) != 1:
        raise ValueError("Unexpected SDK ZCL cleanup")
    return source.replace(ORIGINAL, REPLACEMENT)


if __name__ == "__main__":
    source_path = Path(sys.argv[1])
    source_path.write_text(patch(source_path.read_text()))
