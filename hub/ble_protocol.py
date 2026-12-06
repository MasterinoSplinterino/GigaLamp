import hmac
import json


def parse_command(data, expected_token):
    if not isinstance(data, bytes) or len(data) > 512:
        return None
    try:
        message = json.loads(data.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError):
        return None
    if not isinstance(message, dict):
        return None
    token = message.get("token")
    command = message.get("command")
    if not isinstance(token, str) or not hmac.compare_digest(token, expected_token):
        return None
    if not isinstance(command, str) or not 1 <= len(command) <= 48:
        return None
    return command


def compact_status(status):
    lamps = []
    for lamp in status.get("lamps", []):
        flags = (1 if lamp.get("online") else 0) | (2 if lamp.get("applied") else 0) | (4 if lamp.get("finding") else 0)
        lamps.append([lamp.get("slot", 0), flags])
    return {
        "h": True,
        "o": status.get("online", 0),
        "t": status.get("total", 0),
        "a": status.get("applied", 0),
        "e": status.get("effect", "unknown"),
        "r": status.get("remainingMs", 0),
        "b": status.get("brightness", 0),
        "l": lamps,
    }
