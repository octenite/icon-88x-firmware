"""a88 GUI (T6): a WebView2 window over the a88 engine
(research/FLASH-TOOL-PLAN.md 7.9). The page is local (inlined HTML, CSS and
JS, a strict content policy, no network); the bridge (bridge.py) runs the
engine as a separate process. The GUI holds no flash logic.

  python -I tools/a88gui/gui.py            (from a checkout: uses tools/a88/a88.py)
  a88-gui.exe                              (installed: uses ..\\a88.exe)

Developer only: A88_GUI_MODELS='{"emulate": "tcp://127.0.0.1:PORT",
"mock_j6": STATE, "mock_esp": STATE, "mock_net": FILE}' runs the GUI on
the PC models (all four: test mode), A88_GUI_HOME a separate store.
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)


def page():
    """The page as one HTML string: the build's embedded copy when frozen,
    the ui/ files from a checkout."""
    if getattr(sys, "frozen", False):
        import a88gui_assets
        return a88gui_assets.HTML
    ui = os.path.join(HERE, "ui")
    html = open(os.path.join(ui, "index.html"), encoding="utf-8").read()
    css = open(os.path.join(ui, "style.css"), encoding="utf-8").read()
    js = open(os.path.join(ui, "app.js"), encoding="utf-8").read()
    return build_page(html, css, js)


def build_page(html, css, js):
    """One HTML string. The content policy allows exactly this page's own
    script (by its SHA-256): inline event handlers or any other script that
    reached the page would not run."""
    import base64
    import hashlib
    h = base64.b64encode(hashlib.sha256(js.encode("utf-8")).digest()).decode()
    return html.replace("/*SCRIPT_HASH*/", f"'sha256-{h}'").replace("/*STYLE*/", css).replace("/*SCRIPT*/", js)


def make_bridge():
    import bridge
    models = json.loads(os.environ.get("A88_GUI_MODELS", "{}") or "{}")
    if getattr(sys, "frozen", False) and models:
        models = {}                                   # the installed GUI never runs on models
    test = bool(models) and all(models.get(k) for k in ("emulate", "mock_j6", "mock_esp", "mock_net"))
    if models and not test:
        raise SystemExit("A88_GUI_MODELS must name all four PC models (emulate, mock_j6, mock_esp, mock_net)")
    engine = None
    if not getattr(sys, "frozen", False) and os.environ.get("A88_GUI_ENGINE"):
        engine = [os.environ["A88_GUI_ENGINE"]]          # developer: a built a88.exe (G-T5 for the GUI)
    return bridge.Bridge(engine=engine, models=models, test_mode=test, home=os.environ.get("A88_GUI_HOME") or None)


def storage_path():
    d = os.path.join(os.environ.get("LOCALAPPDATA", os.path.expanduser("~")), "a88", "webview")
    os.makedirs(d, exist_ok=True)
    return d


def main(hidden=False, on_start=None, smoke_test=False):
    import webview
    b = make_bridge()
    b._smoke = smoke_test
    title = "a88 - iCON Artist 88X" + ("  [TEST MODE: PC models]" if b.describe()["test_mode"] else "")
    w = webview.create_window(title, html=page(), js_api=b, width=1180, height=820, min_size=(900, 600),
                              hidden=hidden)
    b._window = w

    def closing():
        if b.active():
            return w.create_confirmation_dialog(
                "A run is in progress",
                "The device action keeps running in the background even if this window closes "
                "(it runs detached). Reopen a88 to follow it. Close the window?")
        return True
    w.events.closing += closing
    webview.start(on_start, (w, b) if on_start else None, gui="edgechromium", private_mode=True,
                  storage_path=storage_path(), debug=False)
    return b


def smoke():
    """a88-gui.exe --smoke: open the (hidden) window, check the page and the
    bridge came up and the engine is where it should be; no engine command
    is run. Exit 0 = OK (the frozen-build test)."""
    import bridge as _b
    res = {}

    def drive(w, b):
        import time
        t0 = time.time()
        while time.time() - t0 < 60 and not w.evaluate_js("!!(window.pywebview && window.pywebview.api)"):
            time.sleep(0.3)
        res["api"] = w.evaluate_js("!!(window.pywebview && window.pywebview.api)")
        res["csp"] = w.evaluate_js("document.querySelector('meta[http-equiv]').content.includes(\"'sha256-\")")
        res["title"] = w.evaluate_js("document.title")
        res["engine"] = os.path.isfile(b._engine[0])
        w.destroy()
    main(hidden=True, on_start=drive, smoke_test=True)
    print(json.dumps(res))
    ok = res.get("api") and res.get("csp") and res.get("engine") and "a88" in (res.get("title") or "")
    return 0 if ok else 1


if __name__ == "__main__":
    if "--smoke" in sys.argv:
        sys.exit(smoke())
    main()
