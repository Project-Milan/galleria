// The browser surface the UI bundle runs against, built on the runtime's native functions
// (globalThis.__native, defined by WebView). The tree, attributes and styles live natively; this file
// gives them the DOM's shape — node objects, events, timers, window, the engine bus — and nothing the
// bundle doesn't use. Loaded before the bundle, once per page.
(function () {
  'use strict';
  const N = globalThis.__native;
  const G = globalThis;

  // ---- node wrappers ------------------------------------------------------
  // One JS object per native node id, created on first sight.
  const wrappers = new Map();
  function node(id) {
    if (!id) return null;
    let w = wrappers.get(id);
    if (w) return w;
    const type = N.nodeType(id);
    if (type === 1) {
      const tag = N.tag(id);
      const cls = tag === 'img' ? HTMLImageElement : tag === 'input' ? HTMLInputElement
        : tag === 'textarea' ? HTMLTextAreaElement : tag === 'style' ? HTMLStyleElement : HTMLElement;
      w = Object.create(cls.prototype);
    } else if (type === 3) w = Object.create(Text.prototype);
    else if (type === 8) w = Object.create(Comment.prototype);
    else if (type === 9) w = Object.create(Document.prototype);
    else w = Object.create(DocumentFragment.prototype);
    w.__id = id;
    w.__listeners = null;
    wrappers.set(id, w);
    if (type === 1) initElement(w);
    return w;
  }
  const idOf = (n) => (n ? n.__id : 0);

  // Removed subtrees leave the map once their frame is over with them still detached, so what the
  // page no longer holds can be collected (React keeps its fibers, and with them every closure of
  // the old tree, on the nodes). A subtree's wrappers go as a group each of them holds: a page that
  // keeps one keeps them all, as a detached tree in a browser is kept whole, and putting one back
  // puts the group back.
  let removed = [];
  const noteRemoved = (id) => { if (id) removed.push(id); };
  function adopt(w) {
    const group = w && w.__orphans;
    if (!group) return;
    for (const o of group) {
      o.__orphans = null;
      wrappers.set(o.__id, o);
    }
  }
  function release() {
    const roots = removed;
    removed = [];
    for (const root of roots) {
      if (root === 1 || N.parent(root)) continue; // put back somewhere since
      const group = [];
      const stack = [root];
      while (stack.length) {
        const id = stack.pop();
        const w = wrappers.get(id);
        if (w) {
          wrappers.delete(id);
          w.__orphans = group;
          group.push(w);
        }
        for (const c of N.children(id)) stack.push(c);
      }
    }
  }

  // ---- events ---------------------------------------------------------------
  class Event {
    constructor(type, init = {}) {
      this.type = String(type);
      this.bubbles = !!init.bubbles;
      this.cancelable = !!init.cancelable;
      this.composed = !!init.composed;
      this.defaultPrevented = false;
      this.target = null;
      this.currentTarget = null;
      this.eventPhase = 0;
      this.timeStamp = clock;
      this.isTrusted = false;
      this.__stop = false;
      this.__stopNow = false;
    }
    preventDefault() { if (this.cancelable) this.defaultPrevented = true; }
    stopPropagation() { this.__stop = true; }
    stopImmediatePropagation() { this.__stop = true; this.__stopNow = true; }
    composedPath() { return this.__path ? this.__path.slice() : []; }
  }
  class CustomEvent extends Event { constructor(t, i = {}) { super(t, i); this.detail = i.detail === undefined ? null : i.detail; } }
  class UIEvent extends Event { constructor(t, i = {}) { super(t, i); this.detail = i.detail || 0; this.view = G; } }
  class FocusEvent extends UIEvent { constructor(t, i = {}) { super(t, i); this.relatedTarget = i.relatedTarget || null; } }
  class MouseEvent extends UIEvent {
    constructor(t, i = {}) {
      super(t, i);
      for (const k of ['screenX', 'screenY', 'clientX', 'clientY', 'button', 'buttons', 'movementX', 'movementY']) this[k] = i[k] || 0;
      for (const k of ['ctrlKey', 'shiftKey', 'altKey', 'metaKey']) this[k] = !!i[k];
      this.pageX = this.clientX; this.pageY = this.clientY;
      this.relatedTarget = i.relatedTarget || null;
    }
    getModifierState() { return false; }
  }
  class PointerEvent extends MouseEvent { constructor(t, i = {}) { super(t, i); this.pointerId = i.pointerId || 1; this.pointerType = i.pointerType || 'mouse'; this.isPrimary = true; } }
  class WheelEvent extends MouseEvent { constructor(t, i = {}) { super(t, i); this.deltaX = i.deltaX || 0; this.deltaY = i.deltaY || 0; this.deltaZ = 0; this.deltaMode = 0; } }
  class KeyboardEvent extends UIEvent {
    constructor(t, i = {}) {
      super(t, i);
      this.key = i.key || ''; this.code = i.code || ''; this.keyCode = i.keyCode || 0; this.which = this.keyCode;
      this.repeat = !!i.repeat; this.location = 0;
      for (const k of ['ctrlKey', 'shiftKey', 'altKey', 'metaKey']) this[k] = !!i[k];
    }
    getModifierState() { return false; }
  }
  class TouchEvent extends UIEvent { constructor(t, i = {}) { super(t, i); this.touches = i.touches || []; this.changedTouches = i.changedTouches || []; this.targetTouches = i.targetTouches || []; } }
  class TransitionEvent extends Event { constructor(t, i = {}) { super(t, i); this.propertyName = i.propertyName || ''; this.elapsedTime = i.elapsedTime || 0; } }
  class AnimationEvent extends Event { constructor(t, i = {}) { super(t, i); this.animationName = i.animationName || ''; this.elapsedTime = i.elapsedTime || 0; } }
  class InputEvent extends UIEvent { constructor(t, i = {}) { super(t, i); this.data = i.data || null; this.inputType = i.inputType || ''; } }

  function report(where, e) { N.log(3, `${where}: ${e && e.stack ? `${e}\n${e.stack}` : e}`); }

  class EventTarget {
    addEventListener(type, fn, opts) {
      if (!fn) return;
      const capture = typeof opts === 'boolean' ? opts : !!(opts && opts.capture);
      const once = !!(opts && typeof opts === 'object' && opts.once);
      if (!this.__listeners) this.__listeners = new Map();
      let list = this.__listeners.get(type);
      if (!list) { list = []; this.__listeners.set(type, list); }
      if (!list.some((l) => l.fn === fn && l.capture === capture)) list.push({ fn, capture, once });
    }
    removeEventListener(type, fn, opts) {
      const capture = typeof opts === 'boolean' ? opts : !!(opts && opts.capture);
      const list = this.__listeners && this.__listeners.get(type);
      if (!list) return;
      const i = list.findIndex((l) => l.fn === fn && l.capture === capture);
      if (i >= 0) list.splice(i, 1);
    }
    dispatchEvent(ev) { return dispatch(this, ev); }
  }

  function invoke(target, ev, capturePhase) {
    ev.currentTarget = target;
    // An on<type> property handler runs with the bubbling listeners.
    const prop = !capturePhase && target[`on${ev.type}`];
    if (typeof prop === 'function') {
      try { if (prop.call(target, ev) === false) ev.preventDefault(); } catch (e) { report(`on${ev.type}`, e); }
    }
    const list = target.__listeners && target.__listeners.get(ev.type);
    if (!list) return;
    for (const l of list.slice()) {
      if (ev.eventPhase !== 2 && l.capture !== capturePhase) continue;
      if (l.once) target.removeEventListener(ev.type, l.fn, l.capture);
      try {
        if (typeof l.fn === 'function') l.fn.call(target, ev); else if (l.fn && l.fn.handleEvent) l.fn.handleEvent(ev);
      } catch (e) { report(`listener ${ev.type}`, e); }
      if (ev.__stopNow) break;
    }
  }

  // Capture from the window down to the target, then bubble back up.
  function dispatch(target, ev) {
    ev.target = target;
    const path = [];
    if (target.__id) {
      for (let id = target.__id; id; id = N.parent(id)) path.push(node(id));
      if (path[path.length - 1] === document) path.push(G);
    } else path.push(target);
    ev.__path = path;
    for (let i = path.length - 1; i > 0 && !ev.__stop; i--) { ev.eventPhase = 1; invoke(path[i], ev, true); }
    if (!ev.__stop) { ev.eventPhase = 2; invoke(path[0], ev, false); }
    if (ev.bubbles) for (let i = 1; i < path.length && !ev.__stop; i++) { ev.eventPhase = 3; invoke(path[i], ev, false); }
    ev.eventPhase = 0;
    ev.currentTarget = null;
    return !ev.defaultPrevented;
  }

  // ---- nodes ----------------------------------------------------------------
  class Node extends EventTarget {
    get nodeType() { return N.nodeType(this.__id); }
    get nodeName() { const t = this.nodeType; return t === 1 ? this.tagName : t === 3 ? '#text' : t === 8 ? '#comment' : t === 9 ? '#document' : '#document-fragment'; }
    get ownerDocument() { return this.__id === 1 ? null : document; }
    get parentNode() { return node(N.parent(this.__id)); }
    get parentElement() { const p = N.parent(this.__id); return p && N.nodeType(p) === 1 ? node(p) : null; }
    get childNodes() { return N.children(this.__id).map(node); }
    get firstChild() { const c = N.children(this.__id); return c.length ? node(c[0]) : null; }
    get lastChild() { const c = N.children(this.__id); return c.length ? node(c[c.length - 1]) : null; }
    get nextSibling() { return sibling(this, 1); }
    get previousSibling() { return sibling(this, -1); }
    get isConnected() { return N.connected(this.__id); }
    hasChildNodes() { return N.children(this.__id).length > 0; }
    appendChild(c) { adopt(c); if (!N.insertBefore(this.__id, idOf(c), 0)) throw new Error('HierarchyRequestError'); return c; }
    insertBefore(c, ref) { adopt(c); if (!N.insertBefore(this.__id, idOf(c), idOf(ref))) throw new Error('HierarchyRequestError'); return c; }
    removeChild(c) { if (!N.removeChild(this.__id, idOf(c))) throw new Error('NotFoundError'); noteRemoved(idOf(c)); return c; }
    replaceChild(n, old) { this.insertBefore(n, old); return this.removeChild(old); }
    remove() { const p = N.parent(this.__id); if (p && N.removeChild(p, this.__id)) noteRemoved(this.__id); }
    contains(other) { return !!other && N.contains(this.__id, idOf(other)); }
    get textContent() { return N.textContent(this.__id); }
    set textContent(v) { N.children(this.__id).forEach(noteRemoved); N.setTextContent(this.__id, v == null ? '' : String(v)); }
    getRootNode() { return N.connected(this.__id) ? document : this; }
    isSameNode(o) { return o === this; }
    compareDocumentPosition(o) { return N.contains(this.__id, idOf(o)) ? 20 : N.contains(idOf(o), this.__id) ? 10 : 1; }
    cloneNode() { throw new Error('cloneNode is not supported'); }
  }
  function sibling(n, dir) {
    const p = N.parent(n.__id);
    if (!p) return null;
    const c = N.children(p);
    const i = c.indexOf(n.__id) + dir;
    return i >= 0 && i < c.length ? node(c[i]) : null;
  }
  Node.ELEMENT_NODE = 1; Node.TEXT_NODE = 3; Node.COMMENT_NODE = 8; Node.DOCUMENT_NODE = 9; Node.DOCUMENT_FRAGMENT_NODE = 11;

  class CharacterData extends Node {
    get data() { return N.data(this.__id); }
    set data(v) { N.setData(this.__id, String(v)); }
    get nodeValue() { return N.data(this.__id); }
    set nodeValue(v) { N.setData(this.__id, v == null ? '' : String(v)); }
    get textContent() { return N.data(this.__id); }
    set textContent(v) { N.setData(this.__id, v == null ? '' : String(v)); }
    get length() { return N.data(this.__id).length; }
  }
  class Text extends CharacterData {}
  class Comment extends CharacterData {}
  class DocumentFragment extends Node {
    querySelector(s) { return query(this.__id, s, true)[0] || null; }
    querySelectorAll(s) { return query(this.__id, s, false); }
  }

  // ---- styles -----------------------------------------------------------------
  // element.style: camelCase or kebab-case names, CSS variables through setProperty, and the
  // numeric shorthands leftPX / topPX / widthPX / heightPX (a number meaning pixels).
  const splitNames = (s) => (s ? s.split('\n') : []);
  const styleNames = (id) => splitNames(N.styleNames(id));
  const attributeNames = (id) => splitNames(N.attributeNames(id));
  const kebabCache = new Map();
  function kebab(prop) {
    let k = kebabCache.get(prop);
    if (k !== undefined) return k;
    if (prop.startsWith('--')) k = prop;
    else {
      k = prop.replace(/[A-Z]/g, (c) => `-${c.toLowerCase()}`);
      if (/^(webkit|moz|ms)-/.test(k)) k = `-${k}`;
    }
    kebabCache.set(prop, k);
    return k;
  }
  const pxShorthand = /^(.*)PX$/;
  function styleFor(id) {
    const api = {
      setProperty(name, value) { N.setStyle(id, String(name), value == null ? '' : String(value)); },
      removeProperty(name) { const v = N.getStyle(id, String(name)); N.setStyle(id, String(name), ''); return v; },
      getPropertyValue(name) { return N.getStyle(id, String(name)); },
      getPropertyPriority() { return ''; },
      item(i) { return styleNames(id)[i] || ''; },
      get length() { return styleNames(id).length; },
      get cssText() { return styleNames(id).map((n) => `${n}: ${N.getStyle(id, n)};`).join(' '); },
      set cssText(v) {
        for (const n of styleNames(id)) N.setStyle(id, n, '');
        for (const decl of String(v).split(';')) {
          const i = decl.indexOf(':');
          if (i > 0) N.setStyle(id, decl.slice(0, i).trim(), decl.slice(i + 1).trim());
        }
      },
    };
    return new Proxy(api, {
      get(t, prop) {
        if (typeof prop !== 'string') return undefined;
        if (prop in t) return t[prop];
        const m = pxShorthand.exec(prop);
        if (m) return parseFloat(N.getStyle(id, kebab(m[1]))) || 0;
        return N.getStyle(id, kebab(prop));
      },
      set(t, prop, value) {
        if (typeof prop !== 'string') return true;
        if (prop === 'cssText') { t.cssText = value; return true; }
        const m = pxShorthand.exec(prop);
        if (m) { N.setStyle(id, kebab(m[1]), value == null || value === '' ? '' : `${Number(value)}px`); return true; }
        N.setStyle(id, kebab(prop), value == null ? '' : String(value));
        return true;
      },
    });
  }

  class DOMRect {
    constructor(x = 0, y = 0, width = 0, height = 0) {
      this.x = x; this.y = y; this.width = width; this.height = height;
      this.left = x; this.top = y; this.right = x + width; this.bottom = y + height;
    }
    toJSON() { return { x: this.x, y: this.y, width: this.width, height: this.height, top: this.top, left: this.left, right: this.right, bottom: this.bottom }; }
  }

  class DOMTokenList {
    constructor(id) { this.__id = id; }
    __list() { return (N.getAttribute(this.__id, 'class') || '').split(/\s+/).filter(Boolean); }
    __set(l) { N.setAttribute(this.__id, 'class', l.join(' ')); }
    add(...c) { const l = this.__list(); for (const x of c) if (!l.includes(x)) l.push(x); this.__set(l); }
    remove(...c) { this.__set(this.__list().filter((x) => !c.includes(x))); }
    toggle(c, force) { const has = this.__list().includes(c); const want = force === undefined ? !has : !!force; if (want !== has) (want ? this.add(c) : this.remove(c)); return want; }
    replace(a, b) { const l = this.__list(); const i = l.indexOf(a); if (i < 0) return false; l[i] = b; this.__set(l); return true; }
    contains(c) { return this.__list().includes(c); }
    item(i) { return this.__list()[i] || null; }
    get length() { return this.__list().length; }
    get value() { return N.getAttribute(this.__id, 'class') || ''; }
    toString() { return this.value; }
    [Symbol.iterator]() { return this.__list()[Symbol.iterator](); }
  }

  function initElement(w) {
    w.__style = null;
    w.__classList = null;
    w.__dataset = null;
  }

  class Element extends Node {
    get tagName() { return N.tag(this.__id).toUpperCase(); }
    get localName() { return N.tag(this.__id); }
    get id() { return N.getAttribute(this.__id, 'id') || ''; }
    set id(v) { N.setAttribute(this.__id, 'id', String(v)); }
    get className() { return N.getAttribute(this.__id, 'class') || ''; }
    set className(v) { N.setAttribute(this.__id, 'class', v == null ? '' : String(v)); }
    get classList() { return this.__classList || (this.__classList = new DOMTokenList(this.__id)); }
    get style() { return this.__style || (this.__style = styleFor(this.__id)); }
    get dataset() {
      if (this.__dataset) return this.__dataset;
      const id = this.__id;
      const attr = (p) => `data-${String(p).replace(/[A-Z]/g, (c) => `-${c.toLowerCase()}`)}`;
      return (this.__dataset = new Proxy({}, {
        get(_, p) { if (typeof p !== 'string') return undefined; const v = N.getAttribute(id, attr(p)); return v === null ? undefined : v; },
        set(_, p, v) { N.setAttribute(id, attr(p), String(v)); return true; },
        deleteProperty(_, p) { N.removeAttribute(id, attr(p)); return true; },
      }));
    }
    // The style attribute is the inline style, both ways.
    setAttribute(k, v) { k = String(k); if (k.toLowerCase() === 'style') this.style.cssText = String(v); else N.setAttribute(this.__id, k, String(v)); }
    getAttribute(k) { k = String(k); if (k.toLowerCase() === 'style') return styleNames(this.__id).length ? this.style.cssText : null; return N.getAttribute(this.__id, k); }
    hasAttribute(k) { return this.getAttribute(k) !== null; }
    removeAttribute(k) { k = String(k); if (k.toLowerCase() === 'style') this.style.cssText = ''; else N.removeAttribute(this.__id, k); }
    toggleAttribute(k, force) { const has = this.hasAttribute(k); const want = force === undefined ? !has : !!force; want ? this.setAttribute(k, '') : this.removeAttribute(k); return want; }
    setAttributeNS(_, k, v) { this.setAttribute(k, v); }
    removeAttributeNS(_, k) { this.removeAttribute(k); }
    getAttributeNames() { return attributeNames(this.__id); }
    get attributes() { return attributeNames(this.__id).map((name) => ({ name, value: N.getAttribute(this.__id, name) })); }
    get children() { return N.children(this.__id).filter((c) => N.nodeType(c) === 1).map(node); }
    get childElementCount() { return this.children.length; }
    get firstElementChild() { return this.children[0] || null; }
    get lastElementChild() { const c = this.children; return c[c.length - 1] || null; }
    get nextElementSibling() { let s = this.nextSibling; while (s && s.nodeType !== 1) s = s.nextSibling; return s; }
    get previousElementSibling() { let s = this.previousSibling; while (s && s.nodeType !== 1) s = s.previousSibling; return s; }
    get innerHTML() { return N.textContent(this.__id); }
    set innerHTML(v) {
      // Only text content (a <style>'s rules) — the bundle builds everything else node by node.
      const s = v == null ? '' : String(v);
      if (/<[a-zA-Z!/]/.test(s) && N.tag(this.__id) !== 'style') N.log(2, `innerHTML markup is not parsed (on <${N.tag(this.__id)}>)`);
      N.children(this.__id).forEach(noteRemoved);
      N.setTextContent(this.__id, s);
    }
    get outerHTML() { return `<${this.localName}>${this.innerHTML}</${this.localName}>`; }
    getBoundingClientRect() { const r = N.rect(this.__id); return new DOMRect(r[0], r[1], r[2], r[3]); }
    getClientRects() { return [this.getBoundingClientRect()]; }
    get clientWidth() { return N.box(this.__id)[2]; }
    get clientHeight() { return N.box(this.__id)[3]; }
    get offsetWidth() { return N.rect(this.__id)[2]; }
    get offsetHeight() { return N.rect(this.__id)[3]; }
    get offsetLeft() { return N.box(this.__id)[0]; }
    get offsetTop() { return N.box(this.__id)[1]; }
    get offsetParent() { return this.parentElement; }
    get scrollWidth() { return N.scrollSize(this.__id)[0]; }
    get scrollHeight() { return N.scrollSize(this.__id)[1]; }
    get scrollLeft() { return N.scroll(this.__id)[0]; }
    set scrollLeft(v) { N.setScroll(this.__id, Number(v) || 0, this.scrollTop); }
    get scrollTop() { return N.scroll(this.__id)[1]; }
    set scrollTop(v) { N.setScroll(this.__id, this.scrollLeft, Number(v) || 0); }
    scrollTo(x, y) { if (typeof x === 'object' && x) { y = x.top !== undefined ? x.top : this.scrollTop; x = x.left !== undefined ? x.left : this.scrollLeft; } N.setScroll(this.__id, Number(x) || 0, Number(y) || 0); }
    scrollBy(x, y) { if (typeof x === 'object' && x) { y = x.top || 0; x = x.left || 0; } this.scrollTo(this.scrollLeft + (Number(x) || 0), this.scrollTop + (Number(y) || 0)); }
    scrollIntoView() {}
    focus() { setFocus(this); }
    blur() { if (focused === this) setFocus(null); }
    click() { dispatch(this, new MouseEvent('click', { bubbles: true, cancelable: true })); }
    matches(s) { return N.matches(this.__id, String(s)); }
    closest(s) { for (let n = this; n && n.nodeType === 1; n = n.parentElement) if (n.matches(s)) return n; return null; }
    querySelector(s) { return query(this.__id, s, true)[0] || null; }
    querySelectorAll(s) { return query(this.__id, s, false); }
    getElementsByTagName(t) { return query(this.__id, t, false); }
    getElementsByClassName(c) { return query(this.__id, `.${String(c).trim().split(/\s+/).join('.')}`, false); }
    animate() { return { cancel() {}, finish() {}, play() {}, pause() {}, reverse() {}, onfinish: null, finished: Promise.resolve(), playState: 'finished' }; }
    getAnimations() { return []; }
    attachShadow() { return this; }
    setPointerCapture() {} releasePointerCapture() {} hasPointerCapture() { return false; }
  }
  class HTMLElement extends Element {
    get hidden() { return this.hasAttribute('hidden'); }
    set hidden(v) { this.toggleAttribute('hidden', !!v); }
    get tabIndex() { const v = this.getAttribute('tabindex'); return v === null ? -1 : Number(v); }
    set tabIndex(v) { this.setAttribute('tabindex', String(v)); }
    get title() { return this.getAttribute('title') || ''; }
    set title(v) { this.setAttribute('title', String(v)); }
  }
  class HTMLImageElement extends HTMLElement {
    get src() { return this.getAttribute('src') || ''; }
    set src(v) { this.setAttribute('src', String(v)); }
    // A new source loads (or fails) after the script that set it: load or error, as a browser fires.
    setAttribute(k, v) {
      const isSrc = String(k).toLowerCase() === 'src';
      const before = isSrc ? this.getAttribute('src') : null;
      super.setAttribute(k, v);
      if (!isSrc || before === String(v)) return;
      const src = String(v);
      G.setTimeout(() => {
        if (this.getAttribute('src') !== src) return; // replaced meanwhile: that one reports
        dispatch(this, new Event(N.imageLoads(src) ? 'load' : 'error'));
      }, 0);
    }
    get complete() { return true; }
    get naturalWidth() { return N.imageSize(this.src)[0]; }
    get naturalHeight() { return N.imageSize(this.src)[1]; }
    get width() { return this.offsetWidth; }
    get height() { return this.offsetHeight; }
    decode() { return Promise.resolve(); }
  }
  // Text fields: the value and the caret live natively, where typing edits them (as the game's
  // engine does: the page reads the value it changed, then hears core:keyboard:changed).
  class HTMLInputElement extends HTMLElement {
    get value() { return N.inputValue(this.__id); }
    set value(v) { N.setInputValue(this.__id, v == null ? '' : String(v)); }
    get selectionStart() { return N.caret(this.__id); }
    get selectionEnd() { return N.caret(this.__id); }
    set selectionStart(v) { N.setCaret(this.__id, Number(v) || 0); }
    set selectionEnd(v) { N.setCaret(this.__id, Number(v) || 0); }
    get maxLength() { const m = this.getAttribute('maxlength'); return m == null ? -1 : Number(m); }
    set maxLength(v) { this.setAttribute('maxlength', String(v)); }
    get type() { return this.getAttribute('type') || 'text'; }
    set type(v) { this.setAttribute('type', String(v)); }
    get disabled() { return this.hasAttribute('disabled'); }
    set disabled(v) { this.toggleAttribute('disabled', !!v); }
    select() { N.setCaret(this.__id, this.value.length); }
    setSelectionRange(start, end) { N.setCaret(this.__id, Number(end ?? start) || 0); }
  }
  class HTMLTextAreaElement extends HTMLInputElement {}
  class HTMLStyleElement extends HTMLElement {}

  // Selector queries run natively (the style system's matcher).
  function query(root, sel, first) {
    return N.query(root, String(sel), !!first).map(node);
  }

  // ---- focus --------------------------------------------------------------------
  let focused = null;
  function setFocus(el) {
    if (focused === el) return;
    const old = focused;
    focused = el;
    N.setFocus(idOf(el));
    if (old) { dispatch(old, new FocusEvent('blur', { relatedTarget: el })); dispatch(old, new FocusEvent('focusout', { bubbles: true, relatedTarget: el })); }
    if (el) { dispatch(el, new FocusEvent('focus', { relatedTarget: old })); dispatch(el, new FocusEvent('focusin', { bubbles: true, relatedTarget: old })); }
  }

  // ---- document -------------------------------------------------------------------
  class Document extends Node {
    createElement(tag) { return node(N.createElement(String(tag))); }
    createElementNS(_, tag) { return node(N.createElement(String(tag))); }
    createTextNode(t) { return node(N.createText(String(t))); }
    createComment(t) { return node(N.createComment(String(t))); }
    createDocumentFragment() { return node(N.createFragment()); }
    createEvent() { return new Event(''); }
    getElementById(id) { return node(N.elementById(String(id))); }
    querySelector(s) { return query(1, s, true)[0] || null; }
    querySelectorAll(s) { return query(1, s, false); }
    getElementsByTagName(t) { return query(1, t, false); }
    getElementsByClassName(c) { return query(1, `.${String(c).trim().split(/\s+/).join('.')}`, false); }
    get documentElement() { return node(N.docNodes()[1]); }
    get head() { return node(N.docNodes()[2]); }
    get body() { return node(N.docNodes()[3]); }
    get activeElement() { return focused || this.body; }
    get readyState() { return 'complete'; }
    get visibilityState() { return 'visible'; }
    get hidden() { return false; }
    get defaultView() { return G; }
    hasFocus() { return true; }
    elementFromPoint(x, y) { return node(N.hitTest(x, y)); }
  }
  const document = node(1);
  document.fonts = { ready: Promise.resolve(), status: 'loaded', add() {}, delete() {}, check: () => true, load: () => Promise.resolve([]), addEventListener() {}, removeEventListener() {} };

  // ---- timers and frames ------------------------------------------------------------
  // Virtual time, advanced by the host's __tick(ms): due timers in order, then one animation frame.
  let clock = 0;
  let nextTimer = 1;
  const timers = new Map();
  let frames = new Map();
  let nextFrame = 1;
  G.setTimeout = (fn, ms, ...args) => { const id = nextTimer++; timers.set(id, { at: clock + Math.max(0, Number(ms) || 0), fn, args, every: 0 }); return id; };
  G.setInterval = (fn, ms, ...args) => { const id = nextTimer++; const every = Math.max(1, Number(ms) || 0); timers.set(id, { at: clock + every, fn, args, every }); return id; };
  G.clearTimeout = G.clearInterval = (id) => { timers.delete(id); };
  G.requestAnimationFrame = (fn) => { const id = nextFrame++; frames.set(id, fn); return id; };
  G.cancelAnimationFrame = (id) => { frames.delete(id); };
  G.queueMicrotask = (fn) => { Promise.resolve().then(fn); };
  G.__tick = (ms) => {
    const until = clock + Math.max(0, ms);
    for (;;) {
      let best = 0, bestAt = Infinity;
      for (const [id, t] of timers) if (t.at <= until && t.at < bestAt) { best = id; bestAt = t.at; }
      if (!best) break;
      const t = timers.get(best);
      clock = Math.max(clock, t.at);
      if (t.every) t.at += t.every; else timers.delete(best);
      try { typeof t.fn === 'function' ? t.fn(...t.args) : (0, eval)(String(t.fn)); } catch (e) { report('timer', e); }
    }
    clock = until;
    const due = frames;
    frames = new Map();
    for (const fn of due.values()) { try { fn(clock); } catch (e) { report('animation frame', e); } }
    release();
    return timers.size + frames.size;
  };
  G.performance = { now: () => clock, timeOrigin: 0, mark() {}, measure() {}, getEntriesByName: () => [], clearMarks() {}, clearMeasures() {} };

  // ---- window ---------------------------------------------------------------------------
  const url = String(N.pageUrl());
  const m = /^([a-z]+:)\/\/([^/]*)([^?#]*)(\?[^#]*)?(#.*)?$/.exec(url) || [];
  G.location = { href: url, protocol: m[1] || 'coui:', host: m[2] || '', hostname: m[2] || '', port: '', pathname: m[3] || '/', search: m[4] || '', hash: m[5] || '', origin: `${m[1] || 'coui:'}//${m[2] || ''}`, reload() {}, assign() {}, replace() {}, toString() { return url; } };
  G.history = { length: 1, state: null, scrollRestoration: 'manual', pushState() {}, replaceState() {}, back() {}, forward() {}, go() {} };
  G.navigator = { userAgent: 'Mozilla/5.0 Cohtml', language: 'en-US', languages: ['en-US'], platform: '', vendor: '', maxTouchPoints: 0, onLine: true, getGamepads: () => [] };
  Object.defineProperty(G, 'innerWidth', { get: () => N.pageInfo()[1] });
  Object.defineProperty(G, 'innerHeight', { get: () => N.pageInfo()[2] });
  G.screen = { get width() { return G.innerWidth; }, get height() { return G.innerHeight; }, get availWidth() { return G.innerWidth; }, get availHeight() { return G.innerHeight; } };
  G.devicePixelRatio = 1;
  G.window = G; G.self = G; G.top = G; G.parent = G; G.frames = G;
  G.document = document;
  Object.assign(G, {
    Node, Element, HTMLElement, HTMLImageElement, HTMLInputElement, HTMLTextAreaElement, HTMLStyleElement,
    Text, Comment, CharacterData, Document, DocumentFragment, EventTarget, DOMRect, DOMTokenList,
    Event, CustomEvent, UIEvent, FocusEvent, MouseEvent, PointerEvent, WheelEvent, KeyboardEvent, TouchEvent,
    TransitionEvent, AnimationEvent, InputEvent,
  });
  G.HTMLDivElement = HTMLElement; G.HTMLSpanElement = HTMLElement; G.HTMLParagraphElement = HTMLElement;
  G.HTMLIFrameElement = class HTMLIFrameElement extends HTMLElement {};
  G.SVGElement = class SVGElement extends Element {};
  // The window as an event target: listeners land at the end of every dispatch path.
  const windowTarget = new EventTarget();
  G.addEventListener = (t, f, o) => windowTarget.addEventListener.call(G, t, f, o);
  G.removeEventListener = (t, f, o) => windowTarget.removeEventListener.call(G, t, f, o);
  G.dispatchEvent = (e) => dispatch(G, e);
  G.__listeners = null;
  G.getComputedStyle = (el) => {
    const id = idOf(el);
    return new Proxy({ getPropertyValue: (p) => N.computedStyle(id, String(p)) }, {
      get(t, p) { if (typeof p !== 'string') return undefined; if (p in t) return t[p]; return N.computedStyle(id, kebab(p)); },
    });
  };
  G.matchMedia = (q) => ({ matches: N.matchMedia(String(q)), media: String(q), onchange: null, addListener() {}, removeListener() {}, addEventListener() {}, removeEventListener() {} });
  G.scrollTo = () => {}; G.scrollBy = () => {};
  G.getSelection = () => ({ removeAllRanges() {}, addRange() {}, rangeCount: 0, toString: () => '' });
  G.alert = () => {}; G.confirm = () => false; G.prompt = () => null;

  const storage = new Map();
  G.localStorage = {
    getItem: (k) => (storage.has(String(k)) ? storage.get(String(k)) : null),
    setItem: (k, v) => { storage.set(String(k), String(v)); },
    removeItem: (k) => { storage.delete(String(k)); },
    clear: () => storage.clear(),
    key: (i) => [...storage.keys()][i] ?? null,
    get length() { return storage.size; },
  };
  G.sessionStorage = G.localStorage;

  G.ResizeObserver = class ResizeObserver { constructor(cb) { this.cb = cb; } observe() {} unobserve() {} disconnect() {} };
  G.MutationObserver = class MutationObserver { constructor(cb) { this.cb = cb; } observe() {} disconnect() {} takeRecords() { return []; } };
  G.IntersectionObserver = class IntersectionObserver { constructor(cb) { this.cb = cb; } observe() {} unobserve() {} disconnect() {} takeRecords() { return []; } };

  G.structuredClone = (v) => (v === undefined ? undefined : JSON.parse(JSON.stringify(v)));
  G.URLSearchParams = class URLSearchParams {
    constructor(s = '') {
      this.__p = [];
      String(s).replace(/^\?/, '').split('&').filter(Boolean).forEach((kv) => {
        const i = kv.indexOf('=');
        const k = i < 0 ? kv : kv.slice(0, i), v = i < 0 ? '' : kv.slice(i + 1);
        this.__p.push([decodeURIComponent(k), decodeURIComponent(v.replace(/\+/g, ' '))]);
      });
    }
    get(k) { const e = this.__p.find((p) => p[0] === k); return e ? e[1] : null; }
    getAll(k) { return this.__p.filter((p) => p[0] === k).map((p) => p[1]); }
    has(k) { return this.__p.some((p) => p[0] === k); }
    set(k, v) { this.delete(k); this.__p.push([k, String(v)]); }
    append(k, v) { this.__p.push([k, String(v)]); }
    delete(k) { this.__p = this.__p.filter((p) => p[0] !== k); }
    forEach(fn) { this.__p.forEach(([k, v]) => fn(v, k, this)); }
    toString() { return this.__p.map(([k, v]) => `${encodeURIComponent(k)}=${encodeURIComponent(v)}`).join('&'); }
  };

  const levels = { log: 1, info: 1, debug: 0, trace: 0, warn: 2, error: 3 };
  const fmt = (a) => { if (typeof a === 'string') return a; if (a instanceof Error) return `${a}\n${a.stack}`; try { return JSON.stringify(a); } catch (e) { return String(a); } };
  G.console = {};
  for (const [name, level] of Object.entries(levels)) G.console[name] = (...args) => N.log(level, args.map(fmt).join(' '));
  G.console.assert = (ok, ...args) => { if (!ok) N.log(3, `assertion failed: ${args.map(fmt).join(' ')}`); };
  for (const name of ['time', 'timeEnd', 'group', 'groupEnd', 'groupCollapsed', 'count', 'table', 'dir']) G.console[name] = () => {};

  // ---- the engine bus ---------------------------------------------------------------------
  const handlers = new Map();
  G.engine = {
    on(name, fn, ctx) { let l = handlers.get(name); if (!l) { l = []; handlers.set(name, l); } l.push({ fn, ctx }); },
    off(name, fn) { const l = handlers.get(name); if (!l) return; const i = l.findIndex((h) => h.fn === fn); if (i >= 0) l.splice(i, 1); },
    trigger(name, ...args) { N.engineTrigger(String(name), JSON.stringify(args)); },
    whenReady: Promise.resolve(),
    isAttached: true,
  };
  G.__engineEmit = (name, argsJson) => {
    const list = handlers.get(name);
    if (!list) return;
    const args = JSON.parse(argsJson).map(revive);
    for (const h of list.slice()) { try { h.fn.apply(h.ctx, args); } catch (e) { report(`engine handler ${name}`, e); } }
  };
  // A value of {"$recorder": name} stands in for data nobody supplied: every property read logs its
  // path, so a run shows the shape the screen expects.
  // {"$method": name} becomes a function calling the engine back; {"$recorder": name} a stand-in.
  function revive(v) {
    if (!v || typeof v !== 'object') return v;
    if (typeof v.$recorder === 'string') return recorder(v.$recorder, '');
    if (typeof v.$method === 'string') {
      const name = v.$method;
      return (...args) => { const r = N.method(name, JSON.stringify(args)); return r === undefined ? undefined : revive(JSON.parse(r)); };
    }
    if (Array.isArray(v)) { for (let i = 0; i < v.length; i++) v[i] = revive(v[i]); return v; }
    for (const k of Object.keys(v)) v[k] = revive(v[k]);
    return v;
  }
  const seenPaths = new Set();
  function recorder(root, path) {
    const key = root + path;
    if (path && !seenPaths.has(key)) { seenPaths.add(key); N.log(0, `shape ${root} ${path}`); }
    return new Proxy(function () {}, {
      get(_, prop) {
        if (prop === Symbol.toPrimitive) return (hint) => (hint === 'number' ? 0 : '');
        if (prop === Symbol.iterator) return function* () {};
        if (prop === 'then' || typeof prop === 'symbol') return undefined;
        if (prop === 'length') return 0;
        if (prop === 'toJSON') return () => `<${key}>`;
        return recorder(root, `${path}.${prop}`);
      },
      // A callback handed to a list method (filter, map, find, …) gets one recording element, so the
      // run also shows the shape of the list's items (`.items[]`).
      apply(_, __, args) {
        const dot = path.lastIndexOf('.');
        const owner = path.slice(0, dot);
        const listMethod = dot >= 0 && /^(filter|map|forEach|find|findIndex|some|every|flatMap)$/.test(path.slice(dot + 1));
        for (const a of listMethod && owner.split('[').length <= 3 ? args : []) {
          if (typeof a !== 'function') continue;
          try { a(recorder(root, `${owner}[]`), 0, recorder(root, owner)); } catch (e) { /* the shape so far is logged */ }
        }
        return recorder(root, `${path}()`);
      },
      has() { return true; },
    });
  }

  // Commands: __commands__[group][name] = { id, callable }.
  G.__commands__ = new Proxy({}, {
    get(_, group) {
      if (typeof group !== 'string') return undefined;
      return new Proxy({}, {
        get(__, name) {
          if (typeof name !== 'string') return undefined;
          return {
            id: 1,
            callable(...args) {
              const r = N.command(group, name, JSON.stringify(args));
              return r === undefined ? undefined : revive(JSON.parse(r));
            },
          };
        },
      });
    },
  });

  // Input from the host: dispatches an event of `kind` at a node (0 = the window).
  const eventKinds = { mouse: MouseEvent, pointer: PointerEvent, wheel: WheelEvent, key: KeyboardEvent, focus: FocusEvent, touch: TouchEvent, ui: UIEvent, transition: TransitionEvent, animation: AnimationEvent, event: Event };
  G.__dispatchEvent = (id, kind, type, initJson) => {
    const init = initJson ? JSON.parse(initJson) : {};
    if (typeof init.relatedTarget === 'number') init.relatedTarget = init.relatedTarget ? node(init.relatedTarget) : null;
    const Cls = eventKinds[kind] || Event;
    const ev = new Cls(type, init);
    ev.isTrusted = true;
    const target = id ? node(id) : (kind === 'key' ? (focused || document.body) : G);
    return dispatch(target, ev);
  };
  G.__fire = (type) => { dispatch(document, new Event(type)); dispatch(G, new Event(type)); };
  G.addEventListener('error', () => {});
})();
