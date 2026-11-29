import 'package:desktop_webview_window/src/webview_impl.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  const channel = MethodChannel('webview_window_test');
  late List<String> calls;
  late Set<int> liveViews;

  setUp(() {
    calls = [];
    liveViews = {1};
    TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger
        .setMockMethodCallHandler(channel, (call) async {
      calls.add(call.method);
      final viewId = (call.arguments as Map)['viewId'] as int;
      // what the native plugins answer for an id they no longer track
      if (!liveViews.contains(viewId)) {
        throw PlatformException(
            code: '0', message: 'can not find webview window for id');
      }
      if (call.method == 'close') liveViews.remove(viewId);
      if (call.method == 'evaluateJavaScript') return 'ok';
      return null;
    });
  });

  tearDown(() {
    TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger
        .setMockMethodCallHandler(channel, null);
  });

  test('closing twice before onWindowClose arrives sends close once', () async {
    final webview = WebviewImpl(1, channel);
    webview.close();
    webview.close();
    await pumpEventQueue();

    expect(calls, ['close']);
  });

  test('calls after close are no-ops instead of throwing', () async {
    final webview = WebviewImpl(1, channel);
    webview.close();

    expect(await webview.evaluateJavaScript('1'), isNull);
    await webview.moveWebviewWindow(0, 0, 10, 10);
    webview.launch('about:blank');
    await pumpEventQueue();

    expect(calls, ['close']);
  });

  test('a window the native side already removed is treated as closed',
      () async {
    final webview = WebviewImpl(1, channel);
    liveViews.clear();

    expect(await webview.evaluateJavaScript('1'), isNull);
    webview.close();
    await pumpEventQueue();
  });

  test('other platform errors still surface', () async {
    final webview = WebviewImpl(2, channel);
    liveViews.add(2);
    TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger
        .setMockMethodCallHandler(channel, (call) async {
      throw PlatformException(code: '1', message: 'script error');
    });

    expect(webview.evaluateJavaScript('1'), throwsA(isA<PlatformException>()));
  });
}
