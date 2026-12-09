"""window.pywebview.api for the iOS web view: Swift passes each call here as JSON and returns the JSON answer."""
import json
import logging
import threading

_lock = threading.Lock()
_backend = None


def _instance():
    global _backend
    with _lock:
        if _backend is None:
            import ios_backend

            logging.basicConfig(level=logging.INFO, format="%(levelname)s %(message)s")
            _backend = ios_backend.IosBackend()
            _backend.start_catalog_refresh()
        return _backend


def handle(request: str) -> str:
    try:
        message = json.loads(request)
        method, args = message["method"], message.get("args") or []
        backend = _instance()
        if method in ("call", "launch"):
            result = getattr(backend, method)(args[0], *(args[1] if len(args) > 1 and args[1] else []))
        elif method in ("system_info", "games_by_folder", "virtual_desktops"):
            result = getattr(backend, method)()
        elif method == "bcd_controller_fix":
            result = backend.bcd_controller_fix(*args[:1])
        else:
            raise ValueError(f"Not available on iOS: {method}")
        return json.dumps({"ok": result}, default=str)
    except Exception as error:
        logging.getLogger("AnyAspectRatio").exception("iOS call failed")
        return json.dumps({"error": str(error) or type(error).__name__})
