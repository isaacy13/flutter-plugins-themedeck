//
// Created by boyan on 10/21/21.
//

#ifndef WEBVIEW_WINDOW_LINUX_WEBVIEW_WINDOW_H_
#define WEBVIEW_WINDOW_LINUX_WEBVIEW_WINDOW_H_

#include <flutter_linux/flutter_linux.h>
#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <functional>

#include <map>
#include <string>

struct WebviewWindowConfiguration {
  std::string title;
  int width = 1280;
  int height = 720;
  int pos_x = 0;
  int pos_y = 0;
  bool show_title_bar = true;
  int title_bar_height = 40;
  bool use_window_position_and_size = false;
  bool open_maximized = false;
};

class WebviewWindow {
 public:
  WebviewWindow(
      FlMethodChannel *method_channel,
      int64_t window_id,
      std::function<void()> on_close_callback,
      const WebviewWindowConfiguration &configuration
  );

  virtual ~WebviewWindow();

  void Navigate(const char *url);

  void RunJavaScriptWhenContentReady(const char *java_script);

  void Close();

  void SetApplicationNameForUserAgent(const std::string &app_name);

  void OnLoadChanged(WebKitLoadEvent load_event);

  void GoBack();

  void GoForward();

  void Reload();

  void StopLoading();

  gboolean DecidePolicy(WebKitPolicyDecision *decision,
                        WebKitPolicyDecisionType type);

  void EvaluateJavaScript(const char *java_script, FlMethodCall* call);

  void RegisterJavaScriptInterface(const std::string &name);

  void UnregisterJavaScriptInterface(const std::string &name);

  void OnScriptMessageReceived(const std::string &name, WebKitJavascriptResult *result);

  void PostWebMessage(const std::string &message, bool is_json);

  void SetVisibility(bool visible);

  void Move(int x, int y, int width, int height);

  void BringToForeground(bool maximized);

  void OpenDevTools();

 private:
  FlMethodChannel *method_channel_;
  int64_t window_id_;
  std::function<void()> on_close_callback_;

  std::string default_user_agent_;

  GtkWidget *window_ = nullptr;
  GtkWidget *webview_ = nullptr;
  GtkBox *box_ = nullptr;

  std::map<std::string, gulong> script_message_handlers_;

  // Stops the webview's signals from reaching this object, which may be
  // deleted while WebKit is still tearing the webview down.
  void DetachWebview();

};

#endif //WEBVIEW_WINDOW_LINUX_WEBVIEW_WINDOW_H_
