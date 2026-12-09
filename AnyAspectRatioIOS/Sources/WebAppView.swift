import SwiftUI
import WebKit

/// The desktop app's page (AnyAspectRatioDesktop/web), with window.pywebview.api answered by ios_bridge.py.
struct WebAppView: UIViewRepresentable {
    func makeCoordinator() -> PythonBridge { PythonBridge() }

    func makeUIView(context: Context) -> WKWebView {
        let controller = WKUserContentController()
        controller.addUserScript(WKUserScript(source: PythonBridge.script, injectionTime: .atDocumentStart, forMainFrameOnly: true))
        controller.addScriptMessageHandler(context.coordinator, contentWorld: .page, name: PythonBridge.handlerName)
        let configuration = WKWebViewConfiguration()
        configuration.userContentController = controller
        let view = WKWebView(frame: .zero, configuration: configuration)
        view.isOpaque = false
        view.backgroundColor = .clear
        view.isInspectable = true
        if let page = Bundle.main.url(forResource: "index", withExtension: "html", subdirectory: "web") {
            view.loadFileURL(page, allowingReadAccessTo: page.deletingLastPathComponent())
        }
        return view
    }

    func updateUIView(_ view: WKWebView, context: Context) {}
}

final class PythonBridge: NSObject, WKScriptMessageHandlerWithReply {
    static let handlerName = "aar"
    static let script = """
    (() => {
      const post = (method, args) => window.webkit.messageHandlers.\(handlerName).postMessage({ method, args }).then((text) => {
        let answer;
        try { answer = JSON.parse(text); } catch { throw { message: String(text) }; }
        if ("error" in answer) throw { message: answer.error };
        return answer.ok;
      });
      const api = {};
      for (const name of ["call", "launch", "system_info", "games_by_folder", "virtual_desktops", "open_folder", "open_url", "pick_path", "bcd_controller_fix"]) {
        api[name] = (...args) => post(name, args);
      }
      window.pywebview = { api, platform: "ios" };
    })();
    """

    private let python = DispatchQueue(label: "python")

    func userContentController(
        _ controller: WKUserContentController, didReceive message: WKScriptMessage,
        replyHandler: @escaping (Any?, String?) -> Void
    ) {
        guard let body = message.body as? [String: Any], let method = body["method"] as? String else {
            replyHandler(Self.answer(error: "Unreadable request"), nil)
            return
        }
        let args = body["args"] as? [Any] ?? []
        switch method {
        case "open_url":
            if let text = args.first as? String, let url = URL(string: text), ["https", "http"].contains(url.scheme ?? "") {
                UIApplication.shared.open(url)
            }
            replyHandler(Self.answer(), nil)
        case "pick_path":
            replyHandler(Self.answer(), nil)
        case "open_folder":
            replyHandler(Self.answer(error: "iOS cannot open game folders from this app."), nil)
        default:
            guard let data = try? JSONSerialization.data(withJSONObject: body), let request = String(data: data, encoding: .utf8) else {
                replyHandler(Self.answer(error: "Unreadable request"), nil)
                return
            }
            python.async {
                let reply = AARCallPython("ios_bridge", "handle", request)
                DispatchQueue.main.async { replyHandler(reply, nil) }
            }
        }
    }

    private static func answer(error: String? = nil) -> String {
        guard let error else { return "{\"ok\": null}" }
        let data = try? JSONSerialization.data(withJSONObject: ["error": error])
        return data.flatMap { String(data: $0, encoding: .utf8) } ?? "{\"error\": \"failed\"}"
    }
}
