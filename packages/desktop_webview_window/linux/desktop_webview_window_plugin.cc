#include "include/desktop_webview_window/desktop_webview_window_plugin.h"

#include <flutter_linux/flutter_linux.h>
#include <gtk/gtk.h>

#include <memory>
#include <cstring>
#include <map>

#include <webkit2/webkit2.h>

#include "webview_window.h"
#include "message_channel_plugin.h"

namespace {

int64_t next_window_id_ = 0;

FlValue *lookup(FlValue *args, const char *key) {
  return fl_value_lookup_string(args, key);
}

int64_t lookup_int(FlValue *args, const char *key, int64_t fallback) {
  auto *value = lookup(args, key);
  if (!value || fl_value_get_type(value) != FL_VALUE_TYPE_INT) {
    return fallback;
  }
  return fl_value_get_int(value);
}

bool lookup_bool(FlValue *args, const char *key, bool fallback) {
  auto *value = lookup(args, key);
  if (!value || fl_value_get_type(value) != FL_VALUE_TYPE_BOOL) {
    return fallback;
  }
  return fl_value_get_bool(value);
}

const char *lookup_string(FlValue *args, const char *key, const char *fallback) {
  auto *value = lookup(args, key);
  if (!value || fl_value_get_type(value) != FL_VALUE_TYPE_STRING) {
    return fallback;
  }
  return fl_value_get_string(value);
}

}

#define WEBVIEW_WINDOW_PLUGIN(obj) \
  (G_TYPE_CHECK_INSTANCE_CAST((obj), webview_window_plugin_get_type(), \
                              WebviewWindowPlugin))

struct _WebviewWindowPlugin {
  GObject parent_instance;
  FlMethodChannel *method_channel;
  std::map<int64_t, std::unique_ptr<WebviewWindow>> *windows;
};

G_DEFINE_TYPE(WebviewWindowPlugin, webview_window_plugin, g_object_get_type())

// Resolves the "viewId" argument of a method call to its window, responding
// with an error (and returning nullptr) when it can't.
static WebviewWindow *webview_window_plugin_get_window(
    WebviewWindowPlugin *self,
    FlMethodCall *method_call) {
  auto *args = fl_method_call_get_args(method_call);
  if (fl_value_get_type(args) != FL_VALUE_TYPE_MAP) {
    fl_method_call_respond_error(method_call, "0", "args is not map", nullptr, nullptr);
    return nullptr;
  }
  auto window_id = lookup_int(args, "viewId", -1);
  auto it = self->windows->find(window_id);
  if (it == self->windows->end()) {
    fl_method_call_respond_error(method_call, "0", "can not found webview for viewId", nullptr, nullptr);
    return nullptr;
  }
  return it->second.get();
}

// Called when a method call is received from Flutter.
static void webview_window_plugin_handle_method_call(
    WebviewWindowPlugin *self,
    FlMethodCall *method_call) {

  const gchar *method = fl_method_call_get_name(method_call);
  auto *args = fl_method_call_get_args(method_call);

  if (strcmp(method, "create") == 0) {
    if (fl_value_get_type(args) != FL_VALUE_TYPE_MAP) {
      fl_method_call_respond_error(method_call, "0", "create args is not map", nullptr, nullptr);
      return;
    }
    WebviewWindowConfiguration configuration;
    configuration.title = lookup_string(args, "title", "");
    configuration.width = static_cast<int>(lookup_int(args, "windowWidth", 1280));
    configuration.height = static_cast<int>(lookup_int(args, "windowHeight", 720));
    configuration.pos_x = static_cast<int>(lookup_int(args, "windowPosX", 0));
    configuration.pos_y = static_cast<int>(lookup_int(args, "windowPosY", 0));
    configuration.show_title_bar = lookup_bool(args, "showTitleBar", true);
    configuration.title_bar_height = static_cast<int>(lookup_int(args, "titleBarHeight", 40));
    configuration.use_window_position_and_size = lookup_bool(args, "useWindowPositionAndSize", false);
    configuration.open_maximized = lookup_bool(args, "openMaximized", false);

    auto window_id = next_window_id_;
    g_object_ref(self);
    auto webview = std::make_unique<WebviewWindow>(
        self->method_channel, window_id,
        [self, window_id]() {
          self->windows->erase(window_id);
          g_object_unref(self);
        }, configuration);
    self->windows->insert({window_id, std::move(webview)});
    next_window_id_++;
    g_autoptr(FlValue) result = fl_value_new_int(window_id);
    fl_method_call_respond_success(method_call, result, nullptr);
    return;
  }

  if (strcmp(method, "clearAll") == 0) {
    for (const auto &item: *self->windows) {
      item.second->Close();
    }
    // If application didn't create a webview, but we called webkit_website_data_manager_clear, there will be a segment fault.
    // To avoid crash, we create a fake webview first and then clear all data.
    auto *web_view = webkit_web_view_new();
    auto *context = webkit_web_view_get_context(WEBKIT_WEB_VIEW(web_view));
    auto *website_data_manager = webkit_web_context_get_website_data_manager(context);
    webkit_website_data_manager_clear(website_data_manager, WEBKIT_WEBSITE_DATA_ALL, 0,
                                      nullptr, nullptr, nullptr);
    fl_method_call_respond_success(method_call, nullptr, nullptr);
    return;
  }

  if (strcmp(method, "isWebviewAvailable") == 0) {
    g_autoptr(FlValue) result = fl_value_new_bool(true);
    fl_method_call_respond_success(method_call, result, nullptr);
    return;
  }

  // Every other method targets an existing webview.
  auto *window = webview_window_plugin_get_window(self, method_call);
  if (!window) {
    return;
  }

  if (strcmp(method, "launch") == 0) {
    window->Navigate(lookup_string(args, "url", "about:blank"));
  } else if (strcmp(method, "addScriptToExecuteOnDocumentCreated") == 0) {
    window->RunJavaScriptWhenContentReady(lookup_string(args, "javaScript", ""));
  } else if (strcmp(method, "setApplicationNameForUserAgent") == 0) {
    window->SetApplicationNameForUserAgent(lookup_string(args, "applicationName", ""));
  } else if (strcmp(method, "back") == 0) {
    window->GoBack();
  } else if (strcmp(method, "forward") == 0) {
    window->GoForward();
  } else if (strcmp(method, "reload") == 0) {
    window->Reload();
  } else if (strcmp(method, "stop") == 0) {
    window->StopLoading();
  } else if (strcmp(method, "close") == 0) {
    window->Close();
  } else if (strcmp(method, "evaluateJavaScript") == 0) {
    // Responds asynchronously once the script has run.
    window->EvaluateJavaScript(lookup_string(args, "javaScriptString", ""), method_call);
    return;
  } else if (strcmp(method, "registerJavaScripInterface") == 0) {
    window->RegisterJavaScriptInterface(lookup_string(args, "name", ""));
  } else if (strcmp(method, "unregisterJavaScripInterface") == 0) {
    window->UnregisterJavaScriptInterface(lookup_string(args, "name", ""));
  } else if (strcmp(method, "postWebMessageAsString") == 0) {
    window->PostWebMessage(lookup_string(args, "webMessage", ""), false);
  } else if (strcmp(method, "postWebMessageAsJson") == 0) {
    window->PostWebMessage(lookup_string(args, "webMessage", "null"), true);
  } else if (strcmp(method, "setWebviewWindowVisibility") == 0) {
    window->SetVisibility(lookup_bool(args, "visible", true));
  } else if (strcmp(method, "moveWebviewWindow") == 0) {
    window->Move(static_cast<int>(lookup_int(args, "left", 0)),
                 static_cast<int>(lookup_int(args, "top", 0)),
                 static_cast<int>(lookup_int(args, "width", 0)),
                 static_cast<int>(lookup_int(args, "height", 0)));
  } else if (strcmp(method, "bringToForeground") == 0) {
    window->BringToForeground(lookup_bool(args, "maximized", false));
  } else if (strcmp(method, "openDevToolsWindow") == 0) {
    window->OpenDevTools();
  } else if (strcmp(method, "setBrightness") == 0) {
    // WebKitGTK follows the GTK theme; nothing to do.
  } else {
    fl_method_call_respond_not_implemented(method_call, nullptr);
    return;
  }
  fl_method_call_respond_success(method_call, nullptr, nullptr);
}

static void webview_window_plugin_dispose(GObject *object) {
  auto *self = WEBVIEW_WINDOW_PLUGIN(object);
  delete self->windows;
  self->windows = nullptr;
  g_clear_object(&self->method_channel);
  G_OBJECT_CLASS(webview_window_plugin_parent_class)->dispose(object);
}

// The channel holds a reference to the plugin and the plugin to the channel,
// so neither is released when its engine shuts down. Without this, the
// webviews of a window whose engine died (e.g. a sub-window destroyed from
// outside) stay on screen with nothing left to close them.
static void on_view_destroyed(GtkWidget *view, gpointer user_data) {
  auto *self = WEBVIEW_WINDOW_PLUGIN(user_data);
  if (self->windows) {
    self->windows->clear();
  }
  if (self->method_channel) {
    fl_method_channel_set_method_call_handler(self->method_channel, nullptr, nullptr, nullptr);
  }
}

static void webview_window_plugin_class_init(WebviewWindowPluginClass *klass) {
  G_OBJECT_CLASS(klass)->dispose = webview_window_plugin_dispose;
}

static void webview_window_plugin_init(WebviewWindowPlugin *self) {
  self->windows = new std::map<int64_t, std::unique_ptr<WebviewWindow>>();
}

static void method_call_cb(FlMethodChannel *channel, FlMethodCall *method_call,
                           gpointer user_data) {
  WebviewWindowPlugin *plugin = WEBVIEW_WINDOW_PLUGIN(user_data);
  webview_window_plugin_handle_method_call(plugin, method_call);
}

void desktop_webview_window_plugin_register_with_registrar(FlPluginRegistrar *registrar) {
  client_message_channel_plugin_register_with_registrar(registrar);

  WebviewWindowPlugin *plugin = WEBVIEW_WINDOW_PLUGIN(
      g_object_new(webview_window_plugin_get_type(), nullptr));

  g_autoptr(FlStandardMethodCodec) codec = fl_standard_method_codec_new();
  g_autoptr(FlMethodChannel) channel =
      fl_method_channel_new(fl_plugin_registrar_get_messenger(registrar),
                            "webview_window",
                            FL_METHOD_CODEC(codec));
  g_object_ref(channel);
  plugin->method_channel = channel;
  fl_method_channel_set_method_call_handler(channel, method_call_cb,
                                            g_object_ref(plugin),
                                            g_object_unref);

  FlView *view = fl_plugin_registrar_get_view(registrar);
  if (view) {
    g_signal_connect_object(view, "destroy", G_CALLBACK(on_view_destroyed), plugin,
                            static_cast<GConnectFlags>(0));
  }

  g_object_unref(plugin);
}
