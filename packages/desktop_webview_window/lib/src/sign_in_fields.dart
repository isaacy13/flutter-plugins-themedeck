/// Name of the native script message handler a click into a sign-in field
/// calls, on macOS.
const signInFieldHandler = 'desktopWebviewSignInField';

/// Injected at document start in every frame of a web view created with
/// `CreateConfiguration.passwordAutoFill` on macOS, in a JavaScript world of
/// its own, so pages neither see it nor post to its handler.
///
/// When the pointer clicks into an empty sign-in field (a username, email or
/// password field), it tells native code once, which then opens the Mac's
/// AutoFill menu at the pointer. Another click into the same field asks again
/// only after the field has lost focus. Programmatic focus, keyboard focus and
/// other fields ask nothing.
///
/// A sign-in field is an enabled, editable `<input>` that is
/// - `type=password` or `type=email`, or
/// - a text or telephone field whose `autocomplete` names `username`,
///   `email`, `current-password` or `new-password`, or
/// - a text field without another `autocomplete` purpose whose name, id,
///   label, `aria-label` or placeholder reads like a username or email.
const signInFieldScript = r'''
(() => {
  if (window.__desktopWebviewSignInFields) return;
  window.__desktopWebviewSignInFields = true;
  const handlers = window.webkit && window.webkit.messageHandlers;
  const handler = handlers && handlers.desktopWebviewSignInField;
  if (!handler) return;

  const credentialTokens = ['username', 'email', 'current-password', 'new-password'];
  // the parts of an autocomplete value that are not its purpose
  const modifiers = ['on', 'off', 'shipping', 'billing', 'home', 'work', 'mobile', 'fax', 'pager', 'webauthn'];
  const nameLike = /user|login|logon|sign.?in|e.?mail|identifier|account/i;

  const text = (node) => (node && node.textContent) || '';
  const labelText = (field) => {
    const parts = [];
    try {
      for (const label of field.labels || []) parts.push(text(label));
      const ids = (field.getAttribute('aria-labelledby') || '').split(/\s+/).filter(Boolean);
      for (const id of ids) parts.push(text(field.ownerDocument.getElementById(id)));
    } catch (_) {}
    return parts.join(' ');
  };

  const isSignInField = (field) => {
    if (!field || field.tagName !== 'INPUT' || field.disabled || field.readOnly) return false;
    const type = String(field.type || 'text').toLowerCase();
    if (type === 'password' || type === 'email') return true;
    if (type !== 'text' && type !== 'tel') return false;
    const purposes = String(field.getAttribute('autocomplete') || '').toLowerCase()
      .split(/\s+/).filter((t) => t && !modifiers.includes(t) && !t.startsWith('section-'));
    if (purposes.some((t) => credentialTokens.includes(t))) return true;
    // a phone number signs in only where the page says so; a field the page
    // gave another purpose (a name, a code, a card) is not a sign-in field
    if (type === 'tel' || purposes.length) return false;
    const words = ['name', 'id', 'aria-label', 'placeholder']
      .map((name) => field.getAttribute(name) || '');
    words.push(labelText(field));
    return nameLike.test(words.join(' '));
  };

  // the element itself, also inside a shadow root
  const fieldOf = (event) => {
    const path = typeof event.composedPath === 'function' ? event.composedPath() : [];
    return path.length ? path[0] : event.target;
  };

  // the field the primary button went down on: only a click there asks
  let pressed = null;
  // the field the menu opened for, until it loses focus
  let offered = null;
  window.addEventListener('pointerdown', (event) => {
    pressed = event.isTrusted && event.button === 0 ? fieldOf(event) : null;
  }, true);
  // after the button is up, so the menu doesn't take the page's mouseup
  window.addEventListener('click', (event) => {
    const field = fieldOf(event);
    const wasPressed = field === pressed;
    pressed = null;
    if (!event.isTrusted || !wasPressed || field === offered) return;
    // filled already, by the user or by AutoFill
    if (!isSignInField(field) || field.value) return;
    offered = field;
    handler.postMessage('');
  }, true);
  window.addEventListener('focusout', (event) => {
    if (fieldOf(event) === offered) offered = null;
  }, true);
})();
''';
