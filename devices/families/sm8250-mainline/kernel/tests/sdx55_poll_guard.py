#!/usr/bin/env python3
"""Validate the SDX55 polling worker's PM/MMIO guard."""

from pathlib import Path
import re
import sys


_WORKER_SIGNATURE = re.compile(
    r"static\s+void\s+mhi_pci_poll_worker\s*\(struct work_struct \*work\)"
)
_LOCK = re.compile(
    r"read_lock_bh\s*\(\s*&mhi_cntrl->pm_lock\s*\)\s*;"
)
_GUARD = re.compile(
    r"if\s*\(\s*MHI_REG_ACCESS_VALID\s*\(\s*mhi_cntrl->pm_state\s*\)\s*&&\s*"
    r"!\s*MHI_PM_IN_ERROR_STATE\s*\(\s*mhi_cntrl->pm_state\s*\)\s*\)\s*\{",
    re.DOTALL,
)
_POLL_CALL = re.compile(
    r"mhi_poll_event_rings\s*\(\s*mhi_cntrl\s*\)\s*;"
)
_UNLOCK = re.compile(
    r"read_unlock_bh\s*\(\s*&mhi_cntrl->pm_lock\s*\)\s*;"
)
_PREPROCESSOR_DIRECTIVE = re.compile(
    r"^\s*(?:#|%:|\?\?=)", re.MULTILINE
)
_CONDITIONAL_DIRECTIVE = re.compile(
    r"^\s*(?:#|%:|\?\?=)\s*(if|ifdef|ifndef|endif)\b", re.MULTILINE
)
_TRIGRAPHS = {
    "=": "#",
    "/": "\\",
    "'": "^",
    "(": "[",
    ")": "]",
    "!": "|",
    "<": "{",
    ">": "}",
    "-": "~",
}
_REQUIRED_IDENTIFIERS = (
    "read_lock_bh",
    "MHI_REG_ACCESS_VALID",
    "MHI_PM_IN_ERROR_STATE",
    "mhi_poll_event_rings",
    "read_unlock_bh",
)


def _matching_brace(source: str, opening: int) -> int:
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return index
    raise ValueError("unterminated brace-delimited block")


def _code_only(source: str) -> str:
    """Apply C trigraph/line-splice phases, then blank comments and literals."""
    source = re.sub(
        r"\?\?([=/'()!<>-])",
        lambda match: _TRIGRAPHS[match.group(1)],
        source,
    )
    source = re.sub(
        r"\\(?:\r\n|\n|\r)",
        "",
        source,
    )
    output = list(source)
    state = "code"
    index = 0

    while index < len(source):
        char = source[index]
        next_char = source[index + 1] if index + 1 < len(source) else ""

        if state == "code":
            if char == "/" and next_char == "*":
                output[index] = output[index + 1] = " "
                state = "block_comment"
                index += 2
                continue
            if char == "/" and next_char == "/":
                output[index] = output[index + 1] = " "
                state = "line_comment"
                index += 2
                continue
            if char == '"':
                output[index] = " "
                state = "string"
            elif char == "'":
                output[index] = " "
                state = "character"
        elif state == "block_comment":
            if char == "*" and next_char == "/":
                output[index] = output[index + 1] = " "
                state = "code"
                index += 2
                continue
            if char != "\n":
                output[index] = " "
        elif state == "line_comment":
            if char == "\n":
                state = "code"
            else:
                output[index] = " "
        elif state in ("string", "character"):
            output[index] = "\n" if char == "\n" else " "
            if char == "\\" and index + 1 < len(source):
                if source[index + 1] != "\n":
                    output[index + 1] = " "
                index += 2
                continue
            if (state == "string" and char == '"') or (
                state == "character" and char == "'"
            ):
                state = "code"

        index += 1

    return "".join(output)


def extract_poll_worker(source: str) -> str:
    code = _code_only(source)
    signature = _WORKER_SIGNATURE.search(code)
    if not signature:
        raise ValueError("missing mhi_pci_poll_worker")

    logical_line_start = code.rfind("\n", 0, signature.start()) + 1
    if _PREPROCESSOR_DIRECTIVE.match(code, logical_line_start):
        raise ValueError("poll worker is inside a preprocessor directive")

    conditional_depth = 0
    for directive in _CONDITIONAL_DIRECTIVE.finditer(code, 0, signature.start()):
        if directive.group(1) == "endif":
            conditional_depth = max(0, conditional_depth - 1)
        else:
            conditional_depth += 1
    if conditional_depth:
        raise ValueError("poll worker is conditionally compiled")

    body_start = re.match(r"\s*\{", code[signature.end() :])
    if not body_start:
        raise ValueError("poll worker body does not immediately follow its signature")
    opening = signature.end() + body_start.end() - 1

    closing = _matching_brace(code, opening)
    return code[signature.start() : closing + 1]


def poll_is_pm_guarded(worker: str) -> bool:
    code = _code_only(worker)
    if _PREPROCESSOR_DIRECTIVE.search(code):
        return False
    if any(
        len(re.findall(rf"\b{re.escape(identifier)}\b", code)) != 1
        for identifier in _REQUIRED_IDENTIFIERS
    ):
        return False

    locks = list(_LOCK.finditer(code))
    guards = list(_GUARD.finditer(code))
    polls = list(_POLL_CALL.finditer(code))
    unlocks = list(_UNLOCK.finditer(code))
    if not (len(locks) == len(guards) == len(polls) == len(unlocks) == 1):
        return False

    lock, guard, poll, unlock = locks[0], guards[0], polls[0], unlocks[0]
    if code[lock.end() : guard.start()].strip():
        return False
    if code[guard.end() : poll.start()].strip():
        return False

    guard_opening = code.rfind("{", guard.start(), guard.end())
    try:
        guard_closing = _matching_brace(code, guard_opening)
    except ValueError:
        return False

    return (
        guard_opening < poll.start()
        and poll.end() <= guard_closing
        and guard_closing < unlock.start()
        and not code[guard_closing + 1 : unlock.start()].strip()
    )


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} <pci_generic.c>", file=sys.stderr)
        return 2

    try:
        source = Path(sys.argv[1]).read_text(encoding="utf-8")
        worker = extract_poll_worker(source)
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1

    if not poll_is_pm_guarded(worker):
        print(
            "event-ring poll is not enclosed by the valid, non-error PM read-side guard",
            file=sys.stderr,
        )
        return 1

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
