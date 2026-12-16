"""A stand-in for the hosted engine that asks to use one tool, for the rows that cannot write their
own script before the editor starts (the graphical rows, whose folder is made by their fixture).

It reads {"tool": ..., "input": ...} from stub_request.json in the folder it runs in, asks the editor
once with that request, and records the editor's answer in perm_resp.txt next to it.
"""
import json
import sys


def emit(obj):
    sys.stdout.write(json.dumps(obj) + "\n")
    sys.stdout.flush()


def main():
    with open("stub_request.json") as fh:
        request = json.load(fh)
    sys.stdin.readline()                                   # the user turn
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "control_request", "request_id": "r1", "request": {
        "subtype": "can_use_tool", "tool_name": request["tool"], "input": request["input"]}})
    answer = sys.stdin.readline()                          # the editor's control_response
    with open("perm_resp.txt", "w") as fh:
        fh.write(answer)
    allowed = '"behavior":"allow"' in answer.replace(" ", "")
    emit({"type": "assistant", "message": {"content": [
        {"type": "text", "text": "ALLOWEDPATH" if allowed else "DENIEDPATH"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})


main()
