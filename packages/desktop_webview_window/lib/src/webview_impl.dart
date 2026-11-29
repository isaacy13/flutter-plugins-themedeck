import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

import 'webview.dart';

class WebviewImpl extends Webview {
  final int viewId;

  final MethodChannel channel;

  final Map<String, JavaScriptMessageHandler> _javaScriptMessageHandlers = {};

  bool _closed = false;

  // set as soon as close() is called; the native side only reports
  // onWindowClose later, and calls in between hit a removed window
  bool _closeRequested = false;

  PromptHandler? _promptHandler;

  final _closeCompleter = Completer<void>();

  OnHistoryChangedCallback? _onHistoryChanged;

  final ValueNotifier<bool> _isNaivgating = ValueNotifier<bool>(false);

  final Set<OnUrlRequestCallback> _onUrlRequestCallbacks = {};

  final Set<OnWebMessageReceivedCallback> _onWebMessageReceivedCallbacks = {};

  WebviewImpl(this.viewId, this.channel);

  @override
  Future<void> get onClose => _closeCompleter.future;

  void onClosed() {
    _closed = true;
    if (!_closeCompleter.isCompleted) {
      _closeCompleter.complete();
    }
  }

  static final _windowGoneMessage = RegExp(r'can not (find|found) webview');

  static bool isWindowGoneError(Object error) =>
      error is PlatformException &&
      error.code == '0' &&
      _windowGoneMessage.hasMatch(error.message ?? '');

  /// Calls [method] on this webview. Once the window is closed (or closing)
  /// calls are no-ops returning null instead of throwing
  /// "can not find webview window for id" from an unawaited future.
  Future<T?> _invoke<T>(String method, Map<String, dynamic> arguments) async {
    if (_closed || _closeRequested) {
      return null;
    }
    try {
      return await channel.invokeMethod<T>(method, {
        "viewId": viewId,
        ...arguments,
      });
    } on PlatformException catch (e) {
      if (!isWindowGoneError(e)) {
        rethrow;
      }
      return null;
    }
  }

  void onJavaScriptMessage(String name, dynamic body) {
    assert(!_closed);
    final handler = _javaScriptMessageHandlers[name];
    assert(handler != null, "handler $name is not registed.");
    handler?.call(name, body);
  }

  String onRunJavaScriptTextInputPanelWithPrompt(
      String prompt, String defaultText) {
    assert(!_closed);
    return _promptHandler?.call(prompt, defaultText) ?? defaultText;
  }

  void onHistoryChanged(bool canGoBack, bool canGoForward) {
    assert(!_closed);
    _onHistoryChanged?.call(canGoBack, canGoForward);
  }

  void onNavigationStarted() {
    _isNaivgating.value = true;
  }

  void notifyUrlChanged(String url) {
    for (final callback in _onUrlRequestCallbacks) {
      callback(url);
    }
  }

  void notifyWebMessageReceived(String message) {
    for (final callback in _onWebMessageReceivedCallbacks) {
      callback(message);
    }
  }

  void onNavigationCompleted() {
    _isNaivgating.value = false;
  }

  @override
  ValueListenable<bool> get isNavigating => _isNaivgating;

  @override
  void registerJavaScriptMessageHandler(
      String name, JavaScriptMessageHandler handler) {
    if (!(Platform.isMacOS || Platform.isLinux)) {
      return;
    }
    assert(!_closed);
    if (_closed) {
      return;
    }
    assert(name.isNotEmpty);
    assert(!_javaScriptMessageHandlers.containsKey(name));
    _javaScriptMessageHandlers[name] = handler;
    _invoke("registerJavaScripInterface", {
      "name": name,
    });
  }

  @override
  void unregisterJavaScriptMessageHandler(String name) {
    if (!(Platform.isMacOS || Platform.isLinux)) {
      return;
    }
    if (_closed) {
      return;
    }
    _invoke("unregisterJavaScripInterface", {
      "name": name,
    });
  }

  @override
  void setPromptHandler(PromptHandler? handler) {
    if (!Platform.isMacOS) {
      return;
    }
    _promptHandler = handler;
  }

  @override
  void launch(String url) async {
    await _invoke("launch", {
      "url": url,
    });
  }

  @override
  void setBrightness(Brightness? brightness) {
    /// -1 : system default
    /// 0 : dark
    /// 1 : light
    if (!Platform.isMacOS) {
      return;
    }
    _invoke("setBrightness", {
      "brightness": brightness?.index ?? -1,
    });
  }

  @override
  void addScriptToExecuteOnDocumentCreated(String javaScript) {
    if (!(Platform.isWindows || Platform.isLinux || Platform.isMacOS)) {
      return;
    }
    assert(javaScript.trim().isNotEmpty);
    _invoke("addScriptToExecuteOnDocumentCreated", {
      "javaScript": javaScript,
    });
  }

  @override
  Future<void> setApplicationNameForUserAgent(String applicationName) async {
    if (!(Platform.isWindows || Platform.isLinux || Platform.isMacOS)) {
      return;
    }
    await _invoke("setApplicationNameForUserAgent", {
      "applicationName": applicationName,
    });
  }

  @override
  Future<void> forward() {
    return _invoke("forward", {});
  }

  @override
  Future<void> setWebviewWindowVisibility(bool visible) {
    return _invoke("setWebviewWindowVisibility", {
      "visible": visible,
    });
  }

  @override
  Future<void> moveWebviewWindow(int left, int top, int width, int height) {
    return _invoke("moveWebviewWindow", {
      "left": left,
      "top": top,
      "width": width,
      "height": height,
    });
  }

  @override
  Future<void> bringToForeground({bool maximized = false}) {
    return _invoke("bringToForeground", {
      "maximized": maximized,
    });
  }

  @override
  Future<void> back() {
    return _invoke("back", {});
  }

  @override
  Future<void> reload() {
    return _invoke("reload", {});
  }

  @override
  Future<void> stop() {
    return _invoke("stop", {});
  }

  @override
  Future<void> openDevToolsWindow() {
    return _invoke('openDevToolsWindow', {});
  }

  @override
  void setOnHistoryChangedCallback(OnHistoryChangedCallback? callback) {
    _onHistoryChanged = callback;
  }

  @override
  void addOnUrlRequestCallback(OnUrlRequestCallback callback) {
    _onUrlRequestCallbacks.add(callback);
  }

  @override
  void removeOnUrlRequestCallback(OnUrlRequestCallback callback) {
    _onUrlRequestCallbacks.remove(callback);
  }

  @override
  void addOnWebMessageReceivedCallback(OnWebMessageReceivedCallback callback) {
    _onWebMessageReceivedCallbacks.add(callback);
  }

  @override
  void removeOnWebMessageReceivedCallback(OnWebMessageReceivedCallback callback) {
    _onWebMessageReceivedCallbacks.remove(callback);
  }

  @override
  void close() {
    if (_closed || _closeRequested) {
      return;
    }
    _invoke("close", {});
    _closeRequested = true;
  }

  @override
  Future<String?> evaluateJavaScript(String javaScript) async {
    final dynamic result = await _invoke("evaluateJavaScript", {
      "javaScriptString": javaScript,
    });
    if (result is String || result == null) {
      return result;
    }
    return json.encode(result);
  }

  @override
  Future<void> postWebMessageAsString(String webMessage) async {
    return _invoke("postWebMessageAsString", {
      "webMessage": webMessage,
    });
  }

  @override
  Future<void> postWebMessageAsJson(String webMessage) async {
    return _invoke("postWebMessageAsJson", {
      "webMessage": webMessage,
    });
  }
}
