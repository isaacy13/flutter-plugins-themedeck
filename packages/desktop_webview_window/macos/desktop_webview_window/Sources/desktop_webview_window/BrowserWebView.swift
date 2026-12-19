//
//  BrowserWebView.swift
//  desktop_webview_window
//

import Cocoa
import WebKit

/// The browser window's web view. A click into a page's sign-in field can open
/// the field's own context menu cut down to its AutoFill items
/// (showAutoFillMenu), so a saved password is one click away instead of
/// right-click, AutoFill, Passwords. macOS offers passwords in a web view by
/// itself only on sites that list the app in their associated domains, which
/// the sites people sign in to here never do; no public API does more.
///
/// Public AppKit and WebKit API only: a right-click the view is sent, and
/// NSView's willOpenMenu(_:with:).
final class BrowserWebView: WKWebView {
  /// How long after showAutoFillMenu a menu that opens is the one it asked
  /// for. WebKit opens it once the page has had the right-click.
  private static let menuWait: TimeInterval = 1.5

  /// When showAutoFillMenu sent its right-click; the next menu is AutoFill.
  private var autoFillRequestedAt: TimeInterval?

  /// The context menu being shown as AutoFill only, and the items it keeps.
  private weak var autoFillMenu: NSMenu?
  private var autoFillItems: [NSMenuItem] = []

  /// Opens the context menu at the pointer, the click into the field having
  /// just put it there, showing only the menu's AutoFill items. Nothing shows
  /// when the page cancels its context menu or the menu has no AutoFill.
  func showAutoFillMenu() {
    guard autoFillMenu == nil, NSApp.isActive, let window = window, window.isKeyWindow
    else { return }
    let location = window.mouseLocationOutsideOfEventStream
    guard bounds.contains(convert(location, from: nil)) else { return }
    let now = ProcessInfo.processInfo.systemUptime
    func event(_ type: NSEvent.EventType) -> NSEvent? {
      NSEvent.mouseEvent(
        with: type, location: location, modifierFlags: [], timestamp: now,
        windowNumber: window.windowNumber, context: nil, eventNumber: 0, clickCount: 1,
        pressure: type == .rightMouseDown ? 1 : 0)
    }
    guard let down = event(.rightMouseDown), let up = event(.rightMouseUp) else { return }
    autoFillRequestedAt = now
    // as a right-click on the field: the page gets contextmenu, WebKit builds
    // the field's menu and AppKit adds AutoFill
    rightMouseDown(with: down)
    rightMouseUp(with: up)
  }

  override func willOpenMenu(_ menu: NSMenu, with event: NSEvent) {
    super.willOpenMenu(menu, with: event)
    guard let requested = autoFillRequestedAt else { return }
    autoFillRequestedAt = nil
    guard ProcessInfo.processInfo.systemUptime - requested < Self.menuWait else { return }
    autoFillMenu = menu
    autoFillItems = []
    #if DEBUG
    print("BrowserWebView AutoFill menu opens: \(AutoFillMenuItems.describe(menu))")
    #endif
    _ = keepOnlyAutoFill(in: menu)
    // AppKit may add AutoFill, Services and the like after this; the menu
    // is cut down again when it starts tracking, before it is drawn
    NotificationCenter.default.addObserver(
      self, selector: #selector(autoFillMenuDidBeginTracking(_:)),
      name: NSMenu.didBeginTrackingNotification, object: menu)
  }

  @objc private func autoFillMenuDidBeginTracking(_ notification: Notification) {
    guard let menu = notification.object as? NSMenu, menu === autoFillMenu else { return }
    #if DEBUG
    print("BrowserWebView AutoFill menu tracks: \(AutoFillMenuItems.describe(menu))")
    #endif
    if !keepOnlyAutoFill(in: menu) {
      // no AutoFill in this menu: nothing shows rather than the whole menu
      for item in menu.items { item.isHidden = true }
      menu.cancelTrackingWithoutAnimation()
    }
  }

  override func didCloseMenu(_ menu: NSMenu, with event: NSEvent?) {
    super.didCloseMenu(menu, with: event)
    guard menu === autoFillMenu else { return }
    NotificationCenter.default.removeObserver(
      self, name: NSMenu.didBeginTrackingNotification, object: menu)
    autoFillMenu = nil
    autoFillItems = []
  }

  /// Leaves only the AutoFill items in |menu|, at its top level. False when
  /// the menu has none (yet).
  private func keepOnlyAutoFill(in menu: NSMenu) -> Bool {
    if autoFillItems.isEmpty {
      guard let source = AutoFillMenuItems.submenu(in: menu) else { return false }
      let items = AutoFillMenuItems.choose(from: source)
      guard !items.isEmpty else { return false }
      for item in items { source.removeItem(item) }
      autoFillItems = items
    }
    for item in menu.items where !autoFillItems.contains(where: { $0 === item }) {
      menu.removeItem(item)
    }
    for item in autoFillItems where item.menu == nil {
      menu.addItem(item)
    }
    return true
  }
}

/// Finds the AutoFill submenu AppKit adds to a text field's context menu
/// (Contacts…, Passwords…, and on some versions more), by its items'
/// commands and identifiers as well as by title, since the titles are in
/// the Mac's language.
enum AutoFillMenuItems {
  /// What an item is called, in every way it can be told apart, lowercased.
  static func names(of item: NSMenuItem, withTitle: Bool = true) -> String {
    [item.identifier?.rawValue, item.action.map(NSStringFromSelector),
     withTitle ? item.title : nil]
      .compactMap { $0 }
      .joined(separator: " ")
      .lowercased()
  }

  static func submenu(in menu: NSMenu) -> NSMenu? {
    // WebKit's own submenus (Spelling, Substitutions, Speech, …) say so
    let candidates = menu.items.filter {
      $0.submenu != nil && $0.identifier?.rawValue.hasPrefix("WKMenuItemIdentifier") != true
    }
    // by its name: AutoFill in English, or an identifier that says so
    if let item = candidates.first(where: {
      names(of: $0).replacingOccurrences(of: " ", with: "").contains("autofill")
    }) {
      return item.submenu
    }
    // in another language, by its items' commands; not by their titles, which
    // a service such as a password manager's can share
    for item in candidates {
      guard let submenu = item.submenu else { continue }
      if submenu.items.isEmpty { submenu.delegate?.menuNeedsUpdate?(submenu) }
      if submenu.items.contains(where: {
        let commands = Self.names(of: $0, withTitle: false)
        return commands.contains("autofill") || commands.contains("password")
      }) {
        return submenu
      }
    }
    return nil
  }

  #if DEBUG
  /// The menu's items with their commands and identifiers, submenus nested.
  static func describe(_ menu: NSMenu) -> String {
    "[" + menu.items.map { item in
      var text = names(of: item)
      if let submenu = item.submenu { text += " " + describe(submenu) }
      return text
    }.joined(separator: ", ") + "]"
  }
  #endif

  /// Passwords… alone where it can be told apart; otherwise every AutoFill
  /// item, so the choice stays in the Mac's language.
  static func choose(from submenu: NSMenu) -> [NSMenuItem] {
    if submenu.items.isEmpty { submenu.delegate?.menuNeedsUpdate?(submenu) }
    let items = submenu.items.filter { !$0.isSeparatorItem && !$0.isHidden }
    let passwords = items.filter { names(of: $0).contains("password") }
    return passwords.isEmpty ? items : passwords
  }
}
