//
// Created by boyan on 10/21/21.
//

#include "webview_window.h"

#include <utility>

#include "message_channel_plugin.h"

namespace {

gboolean on_load_failed_with_tls_errors(
    WebKitWebView *web_view,
    char *failing_uri,
    GTlsCertificate *certificate,
    GTlsCertificateFlags errors,
    gpointer user_data) {
  auto *webview = static_cast<WebviewWindow *>(user_data);
  g_critical("on_load_failed_with_tls_errors: %s %p error= %d", failing_uri, webview, errors);
  // TODO allow certificate for some certificate ?
  // maybe we can use the pem from https://source.chromium.org/chromium/chromium/src/+/master:net/data/ssl/ev_roots/
//  webkit_web_context_allow_tls_certificate_for_host(webkit_web_view_get_context(web_view), certificate, uri->host);
//  webkit_web_view_load_uri(web_view, failing_uri);
  return false;
}

GtkWidget *on_create(WebKitWebView *web_view,
                     WebKitNavigationAction *navigation_action,
                     gpointer user_data) {
  // WebKit expects either a new view related to web_view or nullptr here.
  // Handing back web_view itself aborts in WebCore on some builds, so open
  // user-clicked links in the same view and drop script-opened windows.
  if (webkit_navigation_action_is_user_gesture(navigation_action)) {
    webkit_web_view_load_request(
        web_view, webkit_navigation_action_get_request(navigation_action));
  }
  return nullptr;
}

void on_load_changed(WebKitWebView *web_view,
                     WebKitLoadEvent load_event,
                     gpointer user_data) {
  auto *window = static_cast<WebviewWindow *>(user_data);
  window->OnLoadChanged(load_event);
}

gboolean decide_policy_cb(WebKitWebView *web_view,
                          WebKitPolicyDecision *decision,
                          WebKitPolicyDecisionType type,
                          gpointer user_data) {
  auto *window = static_cast<WebviewWindow *>(user_data);
  return window->DecidePolicy(decision, type);
}

std::string json_escape(const std::string &value) {
  std::string escaped = "\"";
  for (const char c : value) {
    switch (c) {
      case '"': escaped += "\\\""; break;
      case '\\': escaped += "\\\\"; break;
      case '\b': escaped += "\\b"; break;
      case '\f': escaped += "\\f"; break;
      case '\n': escaped += "\\n"; break;
      case '\r': escaped += "\\r"; break;
      case '\t': escaped += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char buffer[8];
          snprintf(buffer, sizeof(buffer), "\\u%04x", c);
          escaped += buffer;
        } else {
          escaped += c;
        }
    }
  }
  escaped += "\"";
  return escaped;
}

}

WebviewWindow::WebviewWindow(
    FlMethodChannel *method_channel,
    int64_t window_id,
    std::function<void()> on_close_callback,
    const WebviewWindowConfiguration &configuration
) : method_channel_(method_channel),
    window_id_(window_id),
    on_close_callback_(std::move(on_close_callback)),
    default_user_agent_() {
  g_object_ref(method_channel_);

  window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  g_signal_connect(G_OBJECT(window_), "destroy",
                   G_CALLBACK(+[](GtkWidget *, gpointer arg) {
                     auto *window = static_cast<WebviewWindow *>(arg);
                     // on_close_callback_ erases this window from the plugin's
                     // map, which deletes it, so notify Dart first and run the
                     // callback last, from a local copy.
                     auto on_close = std::move(window->on_close_callback_);
                     window->DetachWebview();
                     window->window_ = nullptr;
                     g_autoptr(FlValue) args = fl_value_new_map();
                     fl_value_set_take(args, fl_value_new_string("id"), fl_value_new_int(window->window_id_));
                     fl_method_channel_invoke_method(
                         FL_METHOD_CHANNEL(window->method_channel_), "onWindowClose", args,
                         nullptr, nullptr, nullptr);
                     if (on_close) {
                       on_close();
                     }
                   }), this);
  gtk_window_set_title(GTK_WINDOW(window_), configuration.title.c_str());
  gtk_window_set_decorated(GTK_WINDOW(window_), configuration.show_title_bar);

  if (configuration.use_window_position_and_size) {
    gtk_window_move(GTK_WINDOW(window_), configuration.pos_x, configuration.pos_y);
    if (configuration.width > 0 && configuration.height > 0) {
      gtk_window_set_default_size(GTK_WINDOW(window_), configuration.width, configuration.height);
    }
  } else {
    gtk_window_set_default_size(GTK_WINDOW(window_), configuration.width, configuration.height);
    gtk_window_set_position(GTK_WINDOW(window_), GTK_WIN_POS_CENTER);
  }
  if (configuration.open_maximized) {
    gtk_window_maximize(GTK_WINDOW(window_));
  }

  box_ = GTK_BOX(gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
  gtk_container_add(GTK_CONTAINER(window_), GTK_WIDGET(box_));

  // Every title bar is a separate Flutter engine, so only spin one up when it
  // will actually be visible.
  FlView *title_bar = nullptr;
  if (configuration.title_bar_height > 0) {
    g_autoptr(FlDartProject) project = fl_dart_project_new();
    const char *args[] = {"web_view_title_bar", g_strdup_printf("%ld", window_id), nullptr};
    fl_dart_project_set_dart_entrypoint_arguments(project, const_cast<char **>(args));
    title_bar = fl_view_new(project);

    g_autoptr(FlPluginRegistrar) desktop_webview_window_registrar =
        fl_plugin_registry_get_registrar_for_plugin(FL_PLUGIN_REGISTRY(title_bar), "DesktopWebviewWindowPlugin");
    client_message_channel_plugin_register_with_registrar(desktop_webview_window_registrar);

    gtk_widget_set_size_request(GTK_WIDGET(title_bar), -1, configuration.title_bar_height);
    gtk_widget_set_vexpand(GTK_WIDGET(title_bar), FALSE);
    gtk_box_pack_start(box_, GTK_WIDGET(title_bar), FALSE, FALSE, 0);
  }

  // initial web_view
  webview_ = webkit_web_view_new();
  g_signal_connect(G_OBJECT(webview_), "load-failed-with-tls-errors",
                   G_CALLBACK(on_load_failed_with_tls_errors), this);
  g_signal_connect(G_OBJECT(webview_), "create",
                   G_CALLBACK(on_create), this);
  g_signal_connect(G_OBJECT(webview_), "load-changed",
                   G_CALLBACK(on_load_changed), this);
  g_signal_connect(G_OBJECT(webview_), "decide-policy",
                   G_CALLBACK(decide_policy_cb), this);

  auto settings = webkit_web_view_get_settings(WEBKIT_WEB_VIEW(webview_));
  webkit_settings_set_javascript_can_open_windows_automatically(settings, true);
  webkit_settings_set_media_playback_requires_user_gesture(settings, false);
  default_user_agent_ = webkit_settings_get_user_agent(settings);
  gtk_box_pack_end(box_, webview_, true, true, 0);

  gtk_widget_show_all(GTK_WIDGET(window_));
  gtk_widget_grab_focus(GTK_WIDGET(webview_));

  if (title_bar) {
    // FROM: https://github.com/leanflutter/window_manager/pull/343
    // Disconnect all delete-event handlers first in flutter 3.10.1, which causes delete_event not working.
    // Issues from flutter/engine: https://github.com/flutter/engine/pull/40033
    guint handler_id = g_signal_handler_find(window_, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, title_bar);
    if (handler_id > 0) {
      g_signal_handler_disconnect(window_, handler_id);
    }
  }
}

WebviewWindow::~WebviewWindow() {
  DetachWebview();
  // Reached with a live window only when the owning engine shuts down; without
  // this the GTK window (and any media it plays) would outlive its controller.
  if (window_) {
    g_signal_handlers_disconnect_by_data(window_, this);
    gtk_widget_destroy(window_);
  }
  g_object_unref(method_channel_);
}

void WebviewWindow::DetachWebview() {
  if (!webview_) {
    return;
  }
  // script messages find their window through the content manager, which can
  // outlive the webview
  auto *manager = webkit_web_view_get_user_content_manager(WEBKIT_WEB_VIEW(webview_));
  if (g_object_get_data(G_OBJECT(manager), "desktop_webview_window_owner") == this) {
    g_object_set_data(G_OBJECT(manager), "desktop_webview_window_owner", nullptr);
  }
  g_signal_handlers_disconnect_by_data(webview_, this);
  webview_ = nullptr;
}

void WebviewWindow::Navigate(const char *url) {
  webkit_web_view_load_uri(WEBKIT_WEB_VIEW(webview_), url);
}

void WebviewWindow::RunJavaScriptWhenContentReady(const char *java_script) {
  auto *manager = webkit_web_view_get_user_content_manager(WEBKIT_WEB_VIEW(webview_));
  auto *script = webkit_user_script_new(java_script,
                                        WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                                        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,
                                        nullptr,
                                        nullptr);
  webkit_user_content_manager_add_script(manager, script);
  webkit_user_script_unref(script);
}

void WebviewWindow::SetApplicationNameForUserAgent(const std::string &app_name) {
  auto *setting = webkit_web_view_get_settings(WEBKIT_WEB_VIEW(webview_));
  webkit_settings_set_user_agent(setting, (default_user_agent_ + app_name).c_str());
}

void WebviewWindow::Close() {
  if (window_) {
    gtk_window_close(GTK_WINDOW(window_));
  }
}

void WebviewWindow::OnLoadChanged(WebKitLoadEvent load_event) {
  // notify history changed event.
  {
    auto can_go_back = webkit_web_view_can_go_back(WEBKIT_WEB_VIEW(webview_));
    auto can_go_forward = webkit_web_view_can_go_forward(WEBKIT_WEB_VIEW(webview_));
    g_autoptr(FlValue) args = fl_value_new_map();
    fl_value_set_take(args, fl_value_new_string("id"), fl_value_new_int(window_id_));
    fl_value_set_take(args, fl_value_new_string("canGoBack"), fl_value_new_bool(can_go_back));
    fl_value_set_take(args, fl_value_new_string("canGoForward"), fl_value_new_bool(can_go_forward));
    fl_method_channel_invoke_method(
        FL_METHOD_CHANNEL(method_channel_), "onHistoryChanged", args,
        nullptr, nullptr, nullptr);
  }

  // notify load start/finished event.
  switch (load_event) {
    case WEBKIT_LOAD_STARTED: {
      g_autoptr(FlValue) args = fl_value_new_map();
      fl_value_set_take(args, fl_value_new_string("id"), fl_value_new_int(window_id_));
      fl_method_channel_invoke_method(
          FL_METHOD_CHANNEL(method_channel_), "onNavigationStarted", args,
          nullptr, nullptr, nullptr);
      break;
    }
    case WEBKIT_LOAD_FINISHED: {
      g_autoptr(FlValue) args = fl_value_new_map();
      fl_value_set_take(args, fl_value_new_string("id"), fl_value_new_int(window_id_));
      fl_method_channel_invoke_method(
          FL_METHOD_CHANNEL(method_channel_), "onNavigationCompleted", args,
          nullptr, nullptr, nullptr);
      break;
    }
    default :break;
  }

}

void WebviewWindow::GoForward() {
  webkit_web_view_go_forward(WEBKIT_WEB_VIEW(webview_));
}

void WebviewWindow::GoBack() {
  webkit_web_view_go_back(WEBKIT_WEB_VIEW(webview_));
}

void WebviewWindow::Reload() {
  webkit_web_view_reload(WEBKIT_WEB_VIEW(webview_));
}

void WebviewWindow::StopLoading() {
  webkit_web_view_stop_loading(WEBKIT_WEB_VIEW(webview_));
}

gboolean WebviewWindow::DecidePolicy(WebKitPolicyDecision *decision, WebKitPolicyDecisionType type) {
  if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION) {
    auto *navigation_decision = WEBKIT_NAVIGATION_POLICY_DECISION (decision);
    auto *navigation_action = webkit_navigation_policy_decision_get_navigation_action(navigation_decision);
    auto *request = webkit_navigation_action_get_request(navigation_action);
    auto *uri = webkit_uri_request_get_uri(request);
    g_autoptr(FlValue) args = fl_value_new_map();
    fl_value_set_take(args, fl_value_new_string("id"), fl_value_new_int(window_id_));
    fl_value_set_take(args, fl_value_new_string("url"), fl_value_new_string(uri));
    fl_method_channel_invoke_method(
        FL_METHOD_CHANNEL(method_channel_), "onUrlRequested", args,
        nullptr, nullptr, nullptr);
  }
  return false;
}

void WebviewWindow::EvaluateJavaScript(const char *java_script, FlMethodCall *call) {
  webkit_web_view_evaluate_javascript(
      WEBKIT_WEB_VIEW(webview_), java_script, -1, nullptr, nullptr, nullptr,
      [](GObject *object, GAsyncResult *result, gpointer user_data) {
        auto *call = static_cast<FlMethodCall *>(user_data);
        GError *error = nullptr;
        auto *js_result = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(object), result, &error);
        if (!js_result) {
          fl_method_call_respond_error(call, "failed to evaluate javascript.", error->message, nullptr, nullptr);
          g_error_free(error);
        } else {
          auto *js_value = jsc_value_to_json(js_result, 0);
          g_autoptr(FlValue) response = js_value ? fl_value_new_string(js_value) : nullptr;
          fl_method_call_respond_success(call, response, nullptr);
          g_free(js_value);
          g_object_unref(js_result);
        }
        g_object_unref(call);
      },
      g_object_ref(call));
}

void WebviewWindow::RegisterJavaScriptInterface(const std::string &name) {
  if (script_message_handlers_.count(name)) {
    return;
  }
  auto *manager = webkit_web_view_get_user_content_manager(WEBKIT_WEB_VIEW(webview_));
  if (!webkit_user_content_manager_register_script_message_handler(manager, name.c_str())) {
    g_warning("failed to register script message handler: %s", name.c_str());
    return;
  }
  auto *closure_name = g_strdup(name.c_str());
  auto signal = "script-message-received::" + name;
  auto handler_id = g_signal_connect_data(
      manager, signal.c_str(),
      G_CALLBACK(+[](WebKitUserContentManager *manager,
                     WebKitJavascriptResult *result,
                     gpointer user_data) {
        auto *window = static_cast<WebviewWindow *>(
            g_object_get_data(G_OBJECT(manager), "desktop_webview_window_owner"));
        if (window) {
          window->OnScriptMessageReceived(static_cast<const char *>(user_data), result);
        }
      }),
      closure_name,
      [](gpointer data, GClosure *) { g_free(data); },
      G_CONNECT_DEFAULT);
  g_object_set_data(G_OBJECT(manager), "desktop_webview_window_owner", this);
  script_message_handlers_[name] = handler_id;
}

void WebviewWindow::UnregisterJavaScriptInterface(const std::string &name) {
  auto it = script_message_handlers_.find(name);
  if (it == script_message_handlers_.end()) {
    return;
  }
  auto *manager = webkit_web_view_get_user_content_manager(WEBKIT_WEB_VIEW(webview_));
  g_signal_handler_disconnect(manager, it->second);
  webkit_user_content_manager_unregister_script_message_handler(manager, name.c_str());
  script_message_handlers_.erase(it);
}

void WebviewWindow::OnScriptMessageReceived(const std::string &name, WebKitJavascriptResult *result) {
  auto *value = webkit_javascript_result_get_js_value(result);
  gchar *body = jsc_value_is_string(value) ? jsc_value_to_string(value) : jsc_value_to_json(value, 0);
  g_autoptr(FlValue) args = fl_value_new_map();
  fl_value_set_take(args, fl_value_new_string("id"), fl_value_new_int(window_id_));
  fl_value_set_take(args, fl_value_new_string("name"), fl_value_new_string(name.c_str()));
  fl_value_set_take(args, fl_value_new_string("body"), body ? fl_value_new_string(body) : fl_value_new_null());
  fl_method_channel_invoke_method(
      FL_METHOD_CHANNEL(method_channel_), "onJavaScriptMessage", args,
      nullptr, nullptr, nullptr);
  g_free(body);
}

void WebviewWindow::PostWebMessage(const std::string &message, bool is_json) {
  auto data = is_json ? message : json_escape(message);
  auto script = "window.dispatchEvent(new MessageEvent('message', {data: " + data + "}));";
  webkit_web_view_evaluate_javascript(
      WEBKIT_WEB_VIEW(webview_), script.c_str(), -1, nullptr, nullptr, nullptr, nullptr, nullptr);
}

void WebviewWindow::SetVisibility(bool visible) {
  if (visible) {
    gtk_widget_show(window_);
  } else {
    gtk_widget_hide(window_);
  }
}

void WebviewWindow::Move(int x, int y, int width, int height) {
  // A zero-sized frame is how callers hide the window on other platforms.
  if (width <= 0 || height <= 0) {
    gtk_widget_hide(window_);
    return;
  }
  gtk_window_move(GTK_WINDOW(window_), x, y);
  gtk_window_resize(GTK_WINDOW(window_), width, height);
  if (!gtk_widget_get_visible(window_)) {
    gtk_widget_show(window_);
  }
}

void WebviewWindow::BringToForeground(bool maximized) {
  gtk_widget_show(window_);
  if (maximized) {
    gtk_window_maximize(GTK_WINDOW(window_));
  }
  gtk_window_present(GTK_WINDOW(window_));
}

void WebviewWindow::OpenDevTools() {
  auto *settings = webkit_web_view_get_settings(WEBKIT_WEB_VIEW(webview_));
  webkit_settings_set_enable_developer_extras(settings, true);
  webkit_web_inspector_show(webkit_web_view_get_inspector(WEBKIT_WEB_VIEW(webview_)));
}
