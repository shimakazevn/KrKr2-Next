/**
 * @file textrender.cpp
 * @brief TextRenderBase plugin for KiriKiri2.
 *
 * Ported from the drop-in replacement by Hikaru Terazono (3c1u),
 * licensed under Apache-2.0 / MIT.
 * https://github.com/3c1u/TextRender
 */

#include "ncbind.hpp"
#include "FreeTypeFontRasterizer.h"
#include "RectItf.h"
#include "tvpfontstruc.h"
#include "WindowIntf.h"
#include "krkr_egl_context.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#define NCB_MODULE_NAME TJS_W("textrender.dll")

using tjs_ustring = std::basic_string<tjs_char>;
using RgbColor = uint32_t;

#define setprop_t(d, p, ty) \
  { tTJSVariant v(ty(p)); d->PropSet(TJS_MEMBERENSURE, TJS_W(#p), nullptr, &v, d); }

#define setprop_opt_t(d, p, ty) \
  if (p != std::nullopt) { \
    tTJSVariant v(ty(*p)); d->PropSet(TJS_MEMBERENSURE, TJS_W(#p), nullptr, &v, d); \
  } else { \
    tTJSVariant v; d->PropSet(TJS_MEMBERENSURE, TJS_W(#p), nullptr, &v, d); \
  }

#define setprop(d, p) setprop_t(d, p, )

#define setprop_opt(d, p) setprop_opt_t(d, p, )

#define getprop_t(d, p, ty) \
  { tTJSVariant v; \
    if (TJS_SUCCEEDED(d->PropGet(0, TJS_W(#p), nullptr, &v, d)) && v.Type() != tvtVoid) { \
      p = ty((tjs_int)(v)); \
    } }

#define getprop_opt_t(d, p, ty) \
  { tTJSVariant v; \
    if (TJS_SUCCEEDED(d->PropGet(0, TJS_W(#p), nullptr, &v, d)) && v.Type() != tvtVoid) { \
      p = ty(v); \
    } else { p = std::nullopt; } }

#define getprop(d, p) getprop_t(d, p, )

static tjs_ustring variant_to_ustring(const tTJSVariant &v) {
  const tjs_char *s = v.GetString();
  return s ? tjs_ustring(s) : tjs_ustring();
}

static bool ustring_contains(const tjs_ustring &s, tjs_char ch) {
  return s.find(ch) != tjs_ustring::npos;
}

// Reads the first of `names` that the dictionary defines. The original DLL uses
// all-lowercase names (fontsize, linespacing...); camelCase is accepted as well.
template <typename F>
static void read_member(iTJSDispatch2 *dict,
                        std::initializer_list<const tjs_char *> names, F &&f) {
  for (auto name : names) {
    tTJSVariant v;
    if (TJS_SUCCEEDED(dict->PropGet(0, name, nullptr, &v, dict)) &&
        v.Type() != tvtVoid) {
      f(v);
      return;
    }
  }
}

static bool is_word_break_char(tjs_char ch) {
  if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') return true;
  if (ch >= 0x2E80 && ch <= 0x9FFF) return true;
  if (ch >= 0x3040 && ch <= 0x30FF) return true;
  if (ch >= 0xAC00 && ch <= 0xD7AF) return true;
  if (ch >= 0xFF00 && ch <= 0xFFEF) return true;
  return false;
}

struct TextRenderState {
  bool bold = false;
  bool italic = false;
  tjs_ustring face{TJS_W("Signika Negative Medium")};
  int fontSize = 24;
  RgbColor chColor = 0xffffff;
  int rubySize = 10;
  int rubyOffset = -2;
  bool shadow = true;
  RgbColor shadowColor = 0x000000;
  bool edge = false;
  RgbColor edgeColor = 0x0080ff;
  int lineSpacing = 6;
  int pitch = 0;
  int lineSize = 0;
  int bigFontSize = 0;   // 0: derived from fontSize
  int smallFontSize = 0; // 0: derived from fontSize
  int align = -1;        // -1: left, 0: center, 1: right
  int valign = -1;       // -1: top, 0: middle, 1: bottom

  tTJSVariant serialize() const {
    auto dict = TJSCreateDictionaryObject();
    setprop(dict, bold);
    setprop(dict, italic);
    setprop(dict, fontSize);
    { tTJSVariant v(ttstr(face.c_str())); dict->PropSet(TJS_MEMBERENSURE, TJS_W("face"), nullptr, &v, dict); }
    setprop_t(dict, chColor, static_cast<tjs_int>);
    setprop(dict, rubySize);
    setprop(dict, rubyOffset);
    setprop(dict, shadow);
    setprop_t(dict, shadowColor, static_cast<tjs_int>);
    setprop(dict, edge);
    setprop_t(dict, edgeColor, static_cast<tjs_int>);
    setprop(dict, lineSpacing);
    setprop(dict, pitch);
    setprop(dict, lineSize);
    auto res = tTJSVariant(dict, dict);
    dict->Release();
    return res;
  }

  void deserialize(tTJSVariant t) {
    if (t.Type() != tvtObject) return;
    auto dict = t.AsObjectNoAddRef();
    if (!dict) return;
    using Names = std::initializer_list<const tjs_char *>;
    auto flag = [&](Names names, bool &out) {
      read_member(dict, names,
                  [&](const tTJSVariant &v) { out = static_cast<tjs_int>(v) != 0; });
    };
    auto integer = [&](Names names, int &out) {
      read_member(dict, names, [&](const tTJSVariant &v) {
        out = static_cast<int>(static_cast<tjs_int>(v));
      });
    };
    auto color = [&](Names names, RgbColor &out) {
      read_member(dict, names, [&](const tTJSVariant &v) {
        out = static_cast<RgbColor>(static_cast<tjs_int>(v));
      });
    };
    flag({TJS_W("bold")}, bold);
    flag({TJS_W("italic")}, italic);
    read_member(dict, {TJS_W("face")},
                [&](const tTJSVariant &v) { face = variant_to_ustring(v); });
    integer({TJS_W("fontsize"), TJS_W("fontSize")}, fontSize);
    integer({TJS_W("bigfontsize"), TJS_W("bigFontSize")}, bigFontSize);
    integer({TJS_W("smallfontsize"), TJS_W("smallFontSize")}, smallFontSize);
    color({TJS_W("color"), TJS_W("chColor")}, chColor);
    integer({TJS_W("rubysize"), TJS_W("rubySize")}, rubySize);
    integer({TJS_W("rubyoffset"), TJS_W("rubyOffset")}, rubyOffset);
    flag({TJS_W("shadow")}, shadow);
    color({TJS_W("shadowcolor"), TJS_W("shadowColor")}, shadowColor);
    flag({TJS_W("edge")}, edge);
    color({TJS_W("edgecolor"), TJS_W("edgeColor")}, edgeColor);
    integer({TJS_W("linespacing"), TJS_W("lineSpacing")}, lineSpacing);
    integer({TJS_W("pitch")}, pitch);
    integer({TJS_W("linesize"), TJS_W("lineSize")}, lineSize);
    integer({TJS_W("align")}, align);
    integer({TJS_W("valign")}, valign);
  }
};

struct TextRenderOptions {
  tjs_ustring following{
      u"%),:;]}\uff61\uff63\uff9e\uff9f\u3002\uff0c\u3001\uff0e\uff1a\uff1b\u309b\u309c\u30fd\u30fe\u309d\u309e\u3005\u2019\u201d\uff09\u3015\uff3d\uff5d\u3009\u300b\u300d\u300f\u3011\u00b0\u2032\u2033\u2103\uffe0\uff05\u2030\u3000!.?"
      u"\uff64\uff65\uff67\uff68\uff69\uff6a\uff6b\uff6c\uff6d\uff6e\uff6f\uff70\u30fb\uff1f\uff01\u30fc\u3041\u3043\u3045\u3047\u3049\u3063\u3083\u3085\u3087\u308e\u30a1\u30a3\u30a5\u30a7\u30a9\u30c3\u30e3\u30e5\u30e7\u30ee\u30f5\u30f6"};
  tjs_ustring leading{u"\\$([{\uff62\u2018\u201c\uff08\u3014\uff3b\uff5b\u3008\u300a\u300c\u300e\u3010\uffe5\uff04\uffe1"};
  tjs_ustring begin{u"\u300c\u300e\uff08\u2018\u201c\u3014\uff3b\uff5b\u3008\u300a"};
  tjs_ustring end{u"\u300d\u300f\uff09\u2019\u201d\u3015\uff3d\uff5d\u3009\u300b"};
  int kinsokuMax = 0;    // characters that may hang over the right edge
  bool wordBreak = true; // false: only wrap at spaces
  bool ignoreColor = false;
  bool ignoreSize = false;
  bool ignoreDelay = false;
  bool ignoreOverX = false;
  bool ignoreOverY = false;
  bool ignoreRuby = false;
  bool ignoreType = false;  // bold, italic, edge and shadow tags
  bool ignoreFace = false;
  bool ignoreStyle = false; // alignment and pitch tags
  bool ignoreXr = false;    // %n

  void deserialize(tTJSVariant t) {
    if (t.Type() != tvtObject) return;
    auto dict = t.AsObjectNoAddRef();
    if (!dict) return;
    auto text = [&](const tjs_char *name, tjs_ustring &out) {
      read_member(dict, {name},
                  [&](const tTJSVariant &v) { out = variant_to_ustring(v); });
    };
    auto flag = [&](const tjs_char *name, bool &out) {
      read_member(dict, {name},
                  [&](const tTJSVariant &v) { out = static_cast<tjs_int>(v) != 0; });
    };
    text(TJS_W("following"), following);
    text(TJS_W("leading"), leading);
    text(TJS_W("begin"), begin);
    text(TJS_W("end"), end);
    read_member(dict, {TJS_W("kinsoku_max")}, [&](const tTJSVariant &v) {
      kinsokuMax = static_cast<int>(static_cast<tjs_int>(v));
    });
    flag(TJS_W("word_break"), wordBreak);
    flag(TJS_W("ignore_color"), ignoreColor);
    flag(TJS_W("ignore_size"), ignoreSize);
    flag(TJS_W("ignore_delay"), ignoreDelay);
    flag(TJS_W("ignore_over"), ignoreOverX);
    flag(TJS_W("ignore_over"), ignoreOverY);
    flag(TJS_W("ignore_overx"), ignoreOverX);
    flag(TJS_W("ignore_overy"), ignoreOverY);
    flag(TJS_W("ignore_ruby"), ignoreRuby);
    flag(TJS_W("ignore_type"), ignoreType);
    flag(TJS_W("ignore_face"), ignoreFace);
    flag(TJS_W("ignore_style"), ignoreStyle);
    flag(TJS_W("ignore_xr"), ignoreXr);
  }
};

struct RubyInfo {
  int x = 0; // relative to the character it belongs to
  int y = 0;
  int size = 0;
  tjs_ustring text;
};

struct CharacterInfo {
  bool bold = false;
  bool italic = false;
  bool graph = false;
  bool vertical = false;
  tjs_ustring face{TJS_W("user")};
  int x = 0;
  int y = 0;
  int cw = 0;
  int size = 0;
  RgbColor color = 0xffffff;
  bool edge = false;
  RgbColor edgeColor = 0x000000;
  bool shadow = false;
  RgbColor shadowColor = 0x000000;
  tjs_ustring link;
  int linkIndex = -1;
  int delay = 0;
  tjs_ustring text;
  std::optional<RubyInfo> ruby;

  tTJSVariant serialize() const {
    auto dict = TJSCreateDictionaryObject();
    if (ruby) {
      auto rubyDict = TJSCreateDictionaryObject();
      auto put = [&](const tjs_char *name, tTJSVariant v) {
        rubyDict->PropSet(TJS_MEMBERENSURE, name, nullptr, &v, rubyDict);
      };
      put(TJS_W("x"), tTJSVariant(static_cast<tjs_int>(ruby->x)));
      put(TJS_W("y"), tTJSVariant(static_cast<tjs_int>(ruby->y)));
      put(TJS_W("size"), tTJSVariant(static_cast<tjs_int>(ruby->size)));
      put(TJS_W("text"), tTJSVariant(ttstr(ruby->text.c_str())));
      tTJSVariant v(rubyDict, rubyDict);
      rubyDict->Release();
      dict->PropSet(TJS_MEMBERENSURE, TJS_W("ruby"), nullptr, &v, dict);
    }
    setprop(dict, bold);
    setprop(dict, italic);
    setprop(dict, graph);
    setprop(dict, vertical);
    setprop(dict, x);
    setprop(dict, y);
    setprop(dict, cw);
    setprop(dict, size);
    { tTJSVariant v(ttstr(face.c_str())); dict->PropSet(TJS_MEMBERENSURE, TJS_W("face"), nullptr, &v, dict); }
    setprop_t(dict, color, static_cast<tjs_int>);
    setprop(dict, edge);
    setprop_t(dict, edgeColor, static_cast<tjs_int>);
    setprop(dict, shadow);
    setprop_t(dict, shadowColor, static_cast<tjs_int>);
    { tTJSVariant v(ttstr(link.c_str())); dict->PropSet(TJS_MEMBERENSURE, TJS_W("link"), nullptr, &v, dict); }
    setprop(dict, delay);
    { tTJSVariant v(ttstr(text.c_str())); dict->PropSet(TJS_MEMBERENSURE, TJS_W("text"), nullptr, &v, dict); }
    auto res = tTJSVariant(dict, dict);
    dict->Release();
    return res;
  }
};

#define property_accessor(name, type, storage) \
  type get_##name() const { return storage; } \
  void set_##name(type v) { storage = v; }

#define property_accessor_cast(name, type, cast, storage) \
  cast get_##name() const { return cast(storage); } \
  void set_##name(cast v) { storage = type(v); }

#define property_accessor_string(name, storage) \
  tTJSVariant get_##name() const { return tTJSVariant(ttstr(storage.c_str())); } \
  void set_##name(tTJSVariant v) { \
    const tjs_char *s = v.GetString(); \
    storage = s ? tjs_ustring(s) : tjs_ustring(); \
  }

#define property_delegate(name) NCB_PROPERTY(name, get_##name, set_##name);

class TextRenderBase {
public:
  TextRenderBase() : m_rasterizer(new FreeTypeFontRasterizer()) {}
  virtual ~TextRenderBase() {
    if (m_rasterizer) {
      m_rasterizer->Release();
      m_rasterizer = nullptr;
    }
  }

  bool render(tTJSString text, int autoIndent, int diff, int all, bool same);
  static tjs_error renderCallback(tTJSVariant *result, tjs_int numparams,
                                  tTJSVariant **param, iTJSDispatch2 *objthis);
  static tjs_error renderTextCallback(tTJSVariant *result, tjs_int numparams,
                                      tTJSVariant **param,
                                      iTJSDispatch2 *objthis);
  void setFont(tTJSVariant font);
  void setRenderSize(int width, int height);
  void setDefault(tTJSVariant defaultSettings);
  void setOption(tTJSVariant options);
  tTJSVariant getCharacters(int start, int end);
  void clear();
  void done();

  tTJSVariant getKeyWait();
  bool get_renderOver() const { return m_overflow; }
  int get_renderDelay() const { return static_cast<int>(m_time); }
  int get_renderCount() const { return static_cast<int>(m_characters.size()); }
  int get_renderLines() const {
    return m_characters.empty() ? 0 : m_lineCount + 1;
  }
  tTJSVariant get_renderText() const;
  int calcShowCount(int elapsed);
  tTJSVariant renderText(tTJSString text);
  void resetStyle();
  void resetFont();
  void newline() { breakLine(); }
  void setFontScale(double v) { set_fontScale(v); }
  tTJSVariant getRect();
  tTJSVariant getLinkNames();
  tTJSVariant getLinkRects(tTJSVariant index);
  bool isLinkContains(tTJSVariant index, int x, int y);
  tTJSVariant getLinkOfPosition(int x, int y);

  property_accessor(vertical, bool, m_vertical);
  property_accessor(bold, bool, m_state.bold);
  property_accessor(italic, bool, m_state.italic);
  property_accessor_string(face, m_state.face);
  property_accessor(fontSize, int, m_state.fontSize);
  property_accessor_cast(chColor, RgbColor, tjs_int, m_state.chColor);
  property_accessor(rubySize, int, m_state.rubySize);
  property_accessor(rubyOffset, int, m_state.rubyOffset);
  property_accessor(shadow, bool, m_state.shadow);
  property_accessor_cast(shadowColor, RgbColor, tjs_int, m_state.shadowColor);
  property_accessor(edge, bool, m_state.edge);
  property_accessor_cast(edgeColor, RgbColor, tjs_int, m_state.edgeColor);
  property_accessor(lineSpacing, int, m_state.lineSpacing);
  property_accessor(pitch, int, m_state.pitch);
  property_accessor(lineSize, int, m_state.lineSize);

  property_accessor(defaultBold, bool, m_default.bold);
  property_accessor(defaultItalic, bool, m_default.italic);
  property_accessor_string(defaultFace, m_default.face);
  property_accessor(defaultFontSize, int, m_default.fontSize);
  property_accessor_cast(defaultChColor, RgbColor, tjs_int, m_default.chColor);
  property_accessor(defaultRubySize, int, m_default.rubySize);
  property_accessor(defaultRubyOffset, int, m_default.rubyOffset);
  property_accessor(defaultShadow, bool, m_default.shadow);
  property_accessor_cast(defaultShadowColor, RgbColor, tjs_int, m_default.shadowColor);
  property_accessor(defaultEdge, bool, m_default.edge);
  property_accessor_cast(defaultEdgeColor, RgbColor, tjs_int, m_default.edgeColor);
  property_accessor(defaultLineSpacing, int, m_default.lineSpacing);
  property_accessor(defaultPitch, int, m_default.pitch);
  property_accessor(defaultLineSize, int, m_default.lineSize);

  double get_fontScale() const { return m_fontScale; }
  void set_fontScale(double v) {
    m_fontScale = v;
    m_fontDirty = true;
  }
  property_accessor(align, int, m_state.align);
  property_accessor(defaultAlign, int, m_default.align);
  property_accessor(defaultValign, int, m_default.valign);
  property_accessor(defaultBigFontSize, int, m_default.bigFontSize);
  property_accessor(defaultSmallFontSize, int, m_default.smallFontSize);
  int get_renderLeft() const { return getRenderedBounds().left; }
  int get_renderTop() const { return getRenderedBounds().top; }
  int get_renderWidth() const {
    const auto bounds = getRenderedBounds();
    return bounds.right - bounds.left;
  }
  int get_renderHeight() const {
    const auto bounds = getRenderedBounds();
    return bounds.bottom - bounds.top;
  }
  int get_renderRight() const { return getRenderedBounds().right; }
  int get_renderBottom() const { return getRenderedBounds().bottom; }

private:
  struct RenderBounds {
    int left;
    int top;
    int right;
    int bottom;
  };

  struct LinkRect {
    int left;
    int top;
    int width;
    int height;
  };

  // One or more characters that are never separated: a single character, an
  // image, or the characters sharing one ruby.
  struct Unit {
    std::vector<CharacterInfo> chars; // x is relative to the unit
    int width = 0;
    int height = 0;
    int x = 0;

    // Line breaking rules only apply to single characters.
    tjs_char single() const {
      return chars.size() == 1 && chars[0].text.size() == 1 && !chars[0].graph
          ? chars[0].text[0] : 0;
    }
  };

  struct KeyWait {
    int pos;
    int time;
  };

  FontRasterizer *m_rasterizer;
  int m_cachedAscentHeight = 0;
  int m_cachedFontHeight = 24;
  bool m_fontDirty = true;
  bool m_applyingFont = false;

  // Script object being rendered; only set while a render call is running.
  iTJSDispatch2 *m_scriptObject = nullptr;
  // Advance widths for the current font, so each character is measured once.
  std::unordered_map<tjs_char, int> m_widthCache{};

  int m_boxWidth = 0;
  int m_boxHeight = 0;
  int m_x = 0;
  int m_y = 0;
  int m_indent = 0;
  int m_autoIndent = 0;
  bool m_overflow = false;

  // Timing, in milliseconds.
  double m_baseDelay = 0; // per character, as passed to render()
  double m_charDelay = 0; // per character, as changed by %d and %a
  double m_time = 0;      // when the next character appears
  double m_syncTime = 0;  // start of the section that the next %D rescales
  size_t m_syncIndex = 0;
  std::vector<KeyWait> m_keyWait{};

  // The line being laid out.
  std::vector<Unit> m_line{};
  int m_lineSize = 0;     // its height
  int m_hanging = 0;      // characters hanging over the right edge
  size_t m_wordStart = 0; // 1-based unit starting its last word; 0: none
  bool m_lastWasSpace = false;
  int m_lineCount = 0;
  size_t m_valigned = 0;  // characters that already got their vertical offset

  // Ruby waiting for the characters it covers.
  tjs_ustring m_ruby{};
  int m_rubyRemaining = 0;
  Unit m_group{};

  int m_bracketDepth = 0;
  size_t m_bracketKind = 0;
  bool m_vertical = false;
  double m_fontScale = 1.0;

  TextRenderOptions m_options{};
  TextRenderState m_default{};
  TextRenderState m_state{};

  std::vector<CharacterInfo> m_characters{};
  std::vector<tjs_ustring> m_linkNames{};
  int m_currentLinkIndex = -1;

  bool pushText(tjs_char ch, bool &atLineStart, bool &atTextStart);
  bool pushCharacter(tjs_char ch);
  bool pushGraphicalCharacter(const tjs_ustring &graph);
  bool finishGroup();
  bool addUnit(Unit &&unit);
  void placeUnit(Unit &&unit);
  bool commitLine();
  bool breakLine();
  bool isFollowing(const Unit &unit) const;
  bool isLeading(const Unit &unit) const;
  CharacterInfo makeCharacter() const;
  void setFontSize(double size);
  void updateLineSize();
  void synchronize(double time, bool force);
  int measureText(const tjs_ustring &text, int size);
  int scaled(double size) const;
  void applyFont();
  void notifyFontChange();
  int measureCharacter(tjs_char ch);
  double getRequestedFontScale() const;
  double getEffectiveFontScale() const;
  int getEffectiveLineSpacing() const;
  int getAscentHeight();
  RenderBounds getRenderedBounds() const;
  int resolveLinkIndex(const tTJSVariant &index) const;
  std::vector<LinkRect> computeLinkRects(int idx) const;
};

void TextRenderBase::applyFont() {
  if (!m_fontDirty) return;
  m_fontDirty = false;

  tTVPFont font;
  tjs_int h = std::max<tjs_int>(1, static_cast<tjs_int>(
      std::lround(m_state.fontSize * getEffectiveFontScale())));
  font.Height = h;
  m_cachedFontHeight = h;
  font.Flags = static_cast<tjs_uint32>(
      (m_state.bold ? TVP_TF_BOLD : 0) | (m_state.italic ? TVP_TF_ITALIC : 0));
  font.Angle = 0;
  font.Face = ttstr(m_state.face.c_str());
  m_rasterizer->ApplyFont(font);
  m_cachedAscentHeight = m_rasterizer->GetAscentHeight();
  m_widthCache.clear();
  notifyFontChange();

  // The script may have answered by selecting another face.
  if (m_fontDirty && !m_applyingFont) {
    m_applyingFont = true;
    applyFont();
    m_applyingFont = false;
  }
}

// Like the original textrender.dll, let the script select the font on the layer
// it draws to, and measure with that layer. Faces such as the prerendered .tft
// message fonts only exist there; measuring them with our own rasterizer uses
// the metrics of an unrelated fallback font.
void TextRenderBase::notifyFontChange() {
  if (!m_scriptObject) return;
  tTJSVariant state = m_state.serialize();
  tTJSVariant *params[] = { &state };
  m_scriptObject->FuncCall(0, TJS_W("onFontChange"), nullptr, nullptr, 1,
                           params, m_scriptObject);
}

int TextRenderBase::measureCharacter(tjs_char ch) {
  auto found = m_widthCache.find(ch);
  if (found != m_widthCache.end()) return found->second;

  int width = 0;
  bool measured = false;
  if (m_scriptObject) {
    const tjs_char str[] = { ch, 0 };
    tTJSVariant text{ttstr(str)};
    tTJSVariant size(static_cast<tjs_int>(m_cachedFontHeight));
    tTJSVariant *params[] = { &text, &size };
    tTJSVariant result;
    if (TJS_SUCCEEDED(m_scriptObject->FuncCall(0, TJS_W("onGetTextWidth"),
                                               nullptr, &result, 2, params,
                                               m_scriptObject)) &&
        result.Type() != tvtVoid) {
      width = static_cast<int>(static_cast<tjs_int>(result));
      measured = true;
    }
  }
  if (!measured) {
    // No layer to measure with.
    tjs_int w = 0, h = 0;
    m_rasterizer->GetTextExtent(ch, w, h);
    width = w;
  }
  m_widthCache.emplace(ch, width);
  return width;
}

void TextRenderBase::setFont(tTJSVariant font) {
  if (font.Type() != tvtObject) return;
  m_state.deserialize(font);
  m_fontDirty = true;
}

namespace {
struct ScriptObjectScope {
  iTJSDispatch2 *&slot;
  iTJSDispatch2 *previous;
  ScriptObjectScope(iTJSDispatch2 *&s, iTJSDispatch2 *object)
      : slot(s), previous(s) { slot = object; }
  ~ScriptObjectScope() { slot = previous; }
};
} // namespace

tjs_error TextRenderBase::renderCallback(tTJSVariant *result, tjs_int numparams,
                                         tTJSVariant **param,
                                         iTJSDispatch2 *objthis) {
  auto *self = ncbInstanceAdaptor<TextRenderBase>::GetNativeInstance(objthis);
  if (!self) return TJS_E_NATIVECLASSCRASH;
  if (numparams < 1) return TJS_E_BADPARAMCOUNT;
  auto integer = [&](tjs_int i) {
    return i < numparams ? static_cast<int>(static_cast<tjs_int>(*param[i])) : 0;
  };
  ScriptObjectScope scope(self->m_scriptObject, objthis);
  // The layer's font may have been changed since the previous render.
  self->m_fontDirty = true;
  const bool ok = self->render(ttstr(*param[0]), integer(1), integer(2),
                               integer(3), integer(4) != 0);
  if (result) *result = ok;
  return TJS_S_OK;
}

tjs_error TextRenderBase::renderTextCallback(tTJSVariant *result,
                                             tjs_int numparams,
                                             tTJSVariant **param,
                                             iTJSDispatch2 *objthis) {
  auto *self = ncbInstanceAdaptor<TextRenderBase>::GetNativeInstance(objthis);
  if (!self) return TJS_E_NATIVECLASSCRASH;
  if (numparams < 1) return TJS_E_BADPARAMCOUNT;
  ScriptObjectScope scope(self->m_scriptObject, objthis);
  tTJSVariant characters = self->renderText(ttstr(*param[0]));
  if (result) *result = characters;
  return TJS_S_OK;
}

double TextRenderBase::getEffectiveFontScale() const {
  return getRequestedFontScale();
}

double TextRenderBase::getRequestedFontScale() const {
  return (m_fontScale > 0.0) ? m_fontScale : 1.0;
}

int TextRenderBase::getEffectiveLineSpacing() const {
  return m_state.lineSpacing;
}

int TextRenderBase::getAscentHeight() {
  applyFont();
  return m_cachedAscentHeight;
}

int TextRenderBase::scaled(double size) const {
  return std::max(1, static_cast<int>(std::lround(size * getEffectiveFontScale())));
}

void TextRenderBase::updateLineSize() {
  m_lineSize = scaled(std::max(m_state.lineSize, m_state.fontSize));
}

void TextRenderBase::setFontSize(double size) {
  if (m_options.ignoreSize) return;
  m_state.fontSize = std::max(1, static_cast<int>(std::lround(size)));
  m_fontDirty = true;
}

int TextRenderBase::measureText(const tjs_ustring &text, int size) {
  if (m_scriptObject) {
    tTJSVariant str{ttstr(text.c_str())};
    tTJSVariant height(static_cast<tjs_int>(size));
    tTJSVariant *params[] = { &str, &height };
    tTJSVariant result;
    if (TJS_SUCCEEDED(m_scriptObject->FuncCall(0, TJS_W("onGetTextWidth"),
                                               nullptr, &result, 2, params,
                                               m_scriptObject)) &&
        result.Type() != tvtVoid) {
      return static_cast<int>(static_cast<tjs_int>(result));
    }
  }
  return static_cast<int>(text.size()) * size;
}

// Rescales the characters since the last synchronization so that they are all
// shown by `time`. Unless forced, they are only ever sped up.
void TextRenderBase::synchronize(double time, bool force) {
  const double available = time - m_syncTime;
  const double used = m_time - m_syncTime;
  if (available > 0 && used > 0 && (force || used > available)) {
    const double scale = available / used;
    auto rescale = [&](CharacterInfo &ch) {
      if (ch.delay >= m_syncTime) {
        ch.delay = static_cast<int>(m_syncTime + (ch.delay - m_syncTime) * scale);
      }
    };
    for (size_t i = m_syncIndex; i < m_characters.size(); ++i) {
      rescale(m_characters[i]);
    }
    for (auto &unit : m_line) {
      for (auto &ch : unit.chars) rescale(ch);
    }
    m_time = time;
  }
  if (time > m_time) m_time = time;
  m_syncTime = m_time;
  m_syncIndex = m_characters.size();
}

namespace {
// Cursor over the tagged text.
struct TagReader {
  const tTJSString &text;
  size_t pos = 0;
  size_t length;

  explicit TagReader(const tTJSString &t)
      : text(t), length(static_cast<size_t>(t.GetLen())) {}

  bool atEnd() const { return pos >= length; }
  tjs_char peek() const { return atEnd() ? 0 : text[static_cast<tjs_uint>(pos)]; }
  tjs_char next() { return text[static_cast<tjs_uint>(pos++)]; }

  // Reads up to the terminator, which is consumed.
  tjs_ustring until(tjs_char terminator) {
    tjs_ustring out;
    while (!atEnd()) {
      const tjs_char ch = next();
      if (ch == terminator) break;
      out += ch;
    }
    return out;
  }

  // Reads digits and an optional ';'. Empty when there are none.
  std::optional<int> number() {
    bool any = false, negative = false;
    int value = 0;
    while (!atEnd()) {
      const tjs_char ch = peek();
      if (ch == ';') { ++pos; break; }
      if (ch == '-' && !any) negative = true;
      else if (ch >= '0' && ch <= '9') { value = value * 10 + (ch - '0'); any = true; }
      else break;
      ++pos;
    }
    if (!any) return std::nullopt;
    return negative ? -value : value;
  }

  // '1' and '0' set the flag, anything else restores the default.
  // A terminator after the flag is optional.
  bool flag(bool fallback) {
    if (atEnd()) return fallback;
    const tjs_char ch = next();
    if (ch == ';') return fallback;
    if (peek() == ';') ++pos;
    return ch == '1' ? true : ch == '0' ? false : fallback;
  }
};

std::optional<RgbColor> parse_color(const tjs_ustring &str) {
  if (str.empty()) return std::nullopt;
  RgbColor color = 0;
  for (const tjs_char ch : str) {
    RgbColor digit;
    if (ch >= '0' && ch <= '9') digit = ch - '0';
    else if (ch >= 'a' && ch <= 'f') digit = ch - 'a' + 10;
    else if (ch >= 'A' && ch <= 'F') digit = ch - 'A' + 10;
    else break;
    color = (color << 4) | digit;
  }
  return color & 0x00ffffff;
}
} // namespace

// Follows the tag syntax of the original textrender.dll.
bool TextRenderBase::render(tTJSString text, int autoIndent, int diff, int all,
                            bool same) {
  m_autoIndent = autoIndent;
  if (m_overflow) return false;

  if (!same) {
    // Text rendered earlier is already on screen.
    for (auto &ch : m_characters) ch.delay = 0;
    m_time = 0;
    m_keyWait.clear();
  }
  m_syncTime = m_time;
  m_syncIndex = m_characters.size();
  m_baseDelay = m_options.ignoreDelay ? 0 : (diff > 0 ? diff : (all > 0 ? 1 : 0));
  m_charDelay = m_baseDelay;

  auto callScript = [&](const tjs_char *name, const tjs_ustring &arg) {
    tTJSVariant result;
    if (m_scriptObject) {
      tTJSVariant param{ttstr(arg.c_str())};
      tTJSVariant *params[] = { &param };
      m_scriptObject->FuncCall(0, name, nullptr, &result, 1, params, m_scriptObject);
    }
    return result;
  };
  // A number, or the result of an expression written as $expression;
  auto duration = [&](TagReader &in) -> std::optional<int> {
    if (in.peek() != '$') return in.number();
    ++in.pos;
    const auto expression = in.until(';');
    if (expression.empty()) return std::nullopt;
    return static_cast<int>(
        static_cast<tjs_int>(callScript(TJS_W("onEval"), expression)));
  };

  TagReader in(text);
  bool ok = true;
  bool atLineStart = true; // no character since the last line feed
  bool atTextStart = true; // no character yet

  while (ok && !in.atEnd()) {
    const tjs_char ch = in.next();
    switch (ch) {
    case '\r':
      break;
    case '\n':
      ok = breakLine();
      atLineStart = true;
      break;

    case '\\': {
      if (in.atEnd()) break;
      const tjs_char code = in.next();
      switch (code) {
      case 'n': ok = breakLine(); break;
      case 't': ok = pushText('\t', atLineStart, atTextStart); break;
      case 'i': m_indent = m_x; break;
      case 'r': m_indent = 0; break;
      case 'w': { // advance by the width of a full-width space
        applyFont();
        const int width = measureCharacter(0x3000);
        m_x += width > 0 ? width : m_cachedFontHeight;
        atLineStart = atTextStart = false;
        break;
      }
      case 'k': { // wait for a key
        size_t count = m_characters.size();
        for (const auto &unit : m_line) count += unit.chars.size();
        m_keyWait.push_back({static_cast<int>(count), static_cast<int>(m_time)});
        atLineStart = atTextStart = false;
        break;
      }
      case 'x': atLineStart = atTextStart = false; break;
      default: ok = pushText(code, atLineStart, atTextStart); break;
      }
      break;
    }

    case '[': { // [ruby] or [ruby,number of further characters it covers]
      const auto body = in.until(']');
      if (m_options.ignoreRuby || body.empty()) break;
      ok = finishGroup();
      const auto comma = body.rfind(static_cast<tjs_char>(','));
      m_ruby = body.substr(0, comma);
      m_rubyRemaining = 0;
      if (comma != tjs_ustring::npos) {
        for (size_t i = comma + 1; i < body.size(); ++i) {
          if (body[i] < '0' || body[i] > '9') break;
          m_rubyRemaining = m_rubyRemaining * 10 + (body[i] - '0');
        }
      }
      break;
    }

    case '#': {
      const auto color = parse_color(in.until(';'));
      if (!m_options.ignoreColor) m_state.chColor = color.value_or(m_default.chColor);
      break;
    }

    case '&': {
      const auto name = in.until(';');
      if (!name.empty()) ok = pushGraphicalCharacter(name);
      atLineStart = atTextStart = false;
      break;
    }

    case '$': {
      const auto expression = in.until(';');
      if (expression.empty()) break;
      const ttstr value(callScript(TJS_W("onEval"), expression));
      const tjs_ustring result(value.c_str());
      for (const tjs_char c : result) {
        ok = pushText(c, atLineStart, atTextStart);
        if (!ok) break;
      }
      break;
    }

    case '%': {
      if (in.atEnd()) break;
      const tjs_char code = in.next();
      // %e and %s: a flag, or #color;
      auto effect = [&](bool &flag, bool flagDefault, RgbColor &color,
                        RgbColor colorDefault) {
        if (in.peek() == '#') {
          ++in.pos;
          const auto value = parse_color(in.until(';'));
          if (!m_options.ignoreColor) color = value.value_or(colorDefault);
        } else {
          const bool value = in.flag(flagDefault);
          if (!m_options.ignoreType) flag = value;
        }
      };
      auto alignment = [&](int value) {
        if (in.peek() == ';') ++in.pos;
        if (!m_options.ignoreStyle) m_state.align = value;
      };
      switch (code) {
      case ';': setFontSize(m_default.fontSize); break;
      case '%': ok = pushText('%', atLineStart, atTextStart); break;
      case 'b':
      case 'i': {
        bool &target = code == 'b' ? m_state.bold : m_state.italic;
        const bool value = in.flag(code == 'b' ? m_default.bold : m_default.italic);
        if (!m_options.ignoreType && target != value) {
          target = value;
          m_fontDirty = true;
        }
        break;
      }
      case 's':
        effect(m_state.shadow, m_default.shadow, m_state.shadowColor,
               m_default.shadowColor);
        break;
      case 'e':
        effect(m_state.edge, m_default.edge, m_state.edgeColor,
               m_default.edgeColor);
        break;
      case 'r': resetFont(); break;
      case 'C': alignment(0); break;
      case 'R': alignment(1); break;
      case 'L': alignment(-1); break;
      case 'B':
        setFontSize(m_default.bigFontSize > 0 ? m_default.bigFontSize
                                              : m_default.fontSize * 1.5);
        break;
      case 'S':
        setFontSize(m_default.smallFontSize > 0 ? m_default.smallFontSize
                                                : m_default.fontSize * 0.75);
        break;
      case 'f': {
        const auto face = in.until(';');
        if (!m_options.ignoreFace) {
          m_state.face = face.empty() ? m_default.face : face;
          m_fontDirty = true;
        }
        break;
      }
      case 'p': {
        const auto value = in.number();
        if (!m_options.ignoreStyle) m_state.pitch = value.value_or(m_default.pitch);
        break;
      }
      case 'n': {
        const int count = in.number().value_or(1);
        if (!m_options.ignoreXr) {
          for (int i = 0; ok && i < count; ++i) ok = breakLine();
        }
        break;
      }
      case 'd': { // character delay, in percent
        const auto value = in.number();
        m_charDelay = m_baseDelay * value.value_or(100) / 100.0;
        break;
      }
      case 'a': { // character delay
        const auto value = in.number();
        if (!m_options.ignoreDelay) m_charDelay = value ? *value : m_baseDelay;
        break;
      }
      case 'w': { // wait, in percent of the character delay
        const auto value = duration(in);
        m_time += m_baseDelay * value.value_or(100) / 100.0;
        break;
      }
      case 't': { // wait
        const auto value = duration(in);
        if (!m_options.ignoreDelay) m_time += value.value_or(0);
        break;
      }
      case 'D': { // everything so far has to be shown by this time
        std::optional<int> time;
        if (in.peek() == '$') {
          ++in.pos;
          const auto label = in.until(';');
          if (!label.empty()) {
            time = static_cast<int>(
                static_cast<tjs_int>(callScript(TJS_W("onLabel"), label)));
          }
        } else {
          time = in.number();
        }
        if (!m_options.ignoreDelay && time) synchronize(*time, all > 0);
        break;
      }
      case 'l': {
        const auto name = in.until(';');
        if (name.empty()) {
          m_currentLinkIndex = -1;
        } else {
          m_currentLinkIndex = static_cast<int>(m_linkNames.size());
          m_linkNames.push_back(name);
        }
        break;
      }
      case '0': case '1': case '2': case '3': case '4':
      case '5': case '6': case '7': case '8': case '9':
        --in.pos;
        setFontSize(m_default.fontSize * in.number().value_or(100) / 100.0);
        break;
      default: {
        // Unknown tag: skip to its end, but never swallow unterminated text.
        const size_t start = in.pos;
        while (!in.atEnd() && in.peek() != ';') ++in.pos;
        if (in.atEnd()) in.pos = start;
        else ++in.pos;
        break;
      }
      }
      break;
    }

    default:
      ok = pushText(ch, atLineStart, atTextStart);
      break;
    }
  }

  if (ok) ok = finishGroup();
  if (ok) ok = commitLine();
  if (all > 0 && !m_options.ignoreDelay) synchronize(all, true);
  return ok && !m_overflow;
}

// Adds a character of the text, handling the indentation after an opening
// bracket at the start of a line.
bool TextRenderBase::pushText(tjs_char ch, bool &atLineStart, bool &atTextStart) {
  const size_t none = tjs_ustring::npos;
  const size_t opening = m_autoIndent ? m_options.begin.find(ch) : none;
  const size_t closing = m_autoIndent ? m_options.end.find(ch) : none;

  if (m_autoIndent < 0 && atTextStart && opening != none) {
    applyFont();
    m_x -= measureCharacter(ch);
  }
  const bool ok = pushCharacter(ch);
  if (opening != none) {
    if (atLineStart && m_bracketDepth == 0) {
      m_bracketKind = opening;
      m_indent = m_x;
    }
    ++m_bracketDepth;
  } else if (closing != none) {
    if (m_bracketDepth == 1 && m_bracketKind == closing) m_indent = 0;
    if (m_bracketDepth > 0) --m_bracketDepth;
  }
  atLineStart = atTextStart = false;
  return ok;
}

CharacterInfo TextRenderBase::makeCharacter() const {
  CharacterInfo info;
  info.bold = m_state.bold;
  info.italic = m_state.italic;
  info.face = m_state.face;
  info.size = m_cachedFontHeight;
  info.color = m_state.chColor;
  info.edge = m_state.edge;
  info.edgeColor = m_state.edgeColor;
  info.shadow = m_state.shadow;
  info.shadowColor = m_state.shadowColor;
  info.linkIndex = m_currentLinkIndex;
  if (m_currentLinkIndex >= 0 &&
      m_currentLinkIndex < static_cast<int>(m_linkNames.size())) {
    info.link = m_linkNames[m_currentLinkIndex];
  }
  info.delay = static_cast<int>(m_time);
  return info;
}

bool TextRenderBase::pushCharacter(tjs_char ch) {
  applyFont();
  auto info = makeCharacter();
  info.cw = measureCharacter(ch);
  info.text = tjs_ustring(1, ch);
  m_time += m_charDelay;

  auto append = [&](Unit &unit) {
    if (!unit.chars.empty()) unit.width += m_state.pitch;
    info.x = unit.width;
    unit.width += info.cw;
    unit.height = std::max(unit.height, info.size);
    unit.chars.push_back(std::move(info));
  };

  if (!m_ruby.empty()) {
    append(m_group);
    if (m_rubyRemaining > 0) {
      --m_rubyRemaining;
      return true;
    }
    return finishGroup();
  }
  Unit unit;
  append(unit);
  return addUnit(std::move(unit));
}

bool TextRenderBase::pushGraphicalCharacter(const tjs_ustring &graph) {
  if (!finishGroup()) return false;
  applyFont();
  auto info = makeCharacter();
  info.graph = true;
  info.text = graph;
  info.cw = info.size = 0;
  if (m_scriptObject) {
    tTJSVariant name{ttstr(graph.c_str())}, result;
    tTJSVariant *params[] = { &name };
    if (TJS_SUCCEEDED(m_scriptObject->FuncCall(0, TJS_W("onGetGraphSize"),
                                               nullptr, &result, 1, params,
                                               m_scriptObject)) &&
        result.Type() == tvtObject && result.AsObjectNoAddRef()) {
      auto dict = result.AsObjectNoAddRef();
      auto integer = [&](const tjs_char *member, int &out) {
        read_member(dict, {member}, [&](const tTJSVariant &v) {
          out = static_cast<int>(static_cast<tjs_int>(v));
        });
      };
      integer(TJS_W("width"), info.cw);
      integer(TJS_W("height"), info.size);
    }
  }
  if (info.cw <= 0 || info.size <= 0) return true; // image not found
  m_time += m_charDelay;
  Unit unit;
  unit.width = info.cw;
  unit.height = info.size;
  unit.chars.push_back(std::move(info));
  return addUnit(std::move(unit));
}

// Centers the pending ruby over the characters collected for it.
bool TextRenderBase::finishGroup() {
  if (m_group.chars.empty()) {
    m_ruby.clear();
    m_rubyRemaining = 0;
    return true;
  }
  RubyInfo ruby;
  ruby.size = scaled(m_state.rubySize);
  ruby.x = (m_group.width - measureText(m_ruby, ruby.size)) / 2;
  ruby.y = -ruby.size - m_state.rubyOffset;
  ruby.text = m_ruby;
  m_group.chars.front().ruby = std::move(ruby);

  Unit unit = std::move(m_group);
  m_group = Unit();
  m_ruby.clear();
  m_rubyRemaining = 0;
  return addUnit(std::move(unit));
}

bool TextRenderBase::isFollowing(const Unit &unit) const {
  const tjs_char ch = unit.single();
  return ch && ustring_contains(m_options.following, ch);
}

bool TextRenderBase::isLeading(const Unit &unit) const {
  const tjs_char ch = unit.single();
  return ch && ustring_contains(m_options.leading, ch);
}

// Puts a unit on the current line, wrapping first when it does not fit.
bool TextRenderBase::addUnit(Unit &&unit) {
  if ((m_line.empty() && m_x <= m_indent) || m_boxWidth <= 0 ||
      m_options.ignoreOverX || m_x + unit.width <= m_boxWidth) {
    placeUnit(std::move(unit));
    return true;
  }

  // Units that move to the next line, last one first.
  std::vector<Unit> carried;
  auto carry = [&] {
    m_x = m_line.back().x;
    carried.push_back(std::move(m_line.back()));
    m_line.pop_back();
  };
  auto isLatin = [](const Unit &u) {
    const tjs_char ch = u.single();
    return ch && !is_word_break_char(ch);
  };

  // Wrap at a space when the language asks for it. Even when it does not, never
  // cut through a word written in Latin letters.
  bool atWord = m_wordStart > 0 && m_wordStart <= m_line.size();
  if (atWord && m_options.wordBreak) {
    atWord = isLatin(unit);
    for (size_t i = m_wordStart - 1; atWord && i < m_line.size(); ++i) {
      atWord = isLatin(m_line[i]);
    }
  }

  if (atWord) {
    const size_t keep = m_wordStart - 1;
    while (m_line.size() > keep) carry();
  } else if (isFollowing(unit)) {
    if (m_hanging < m_options.kinsokuMax) {
      ++m_hanging;
      placeUnit(std::move(unit));
      return true;
    }
    while (m_hanging > 0 && m_line.size() > 1) {
      carry();
      --m_hanging;
    }
    if (m_line.size() > 1 && !isFollowing(m_line.back())) carry();
  } else {
    if (m_line.size() > 2 && isLeading(m_line[m_line.size() - 2]) &&
        isLeading(m_line.back())) {
      carry();
    }
    if (m_line.size() > 1 && isLeading(m_line.back())) carry();
  }

  if (!breakLine()) return false;
  for (auto it = carried.rbegin(); it != carried.rend(); ++it) {
    if (!addUnit(std::move(*it))) return false;
  }
  return addUnit(std::move(unit));
}

void TextRenderBase::placeUnit(Unit &&unit) {
  const bool isSpace = unit.single() == ' ';
  unit.x = m_x;
  m_x += unit.width + m_state.pitch;
  m_line.push_back(std::move(unit));
  if (m_lastWasSpace && !isSpace) m_wordStart = m_line.size();
  m_lastWasSpace = isSpace;
}

// Fixes the position of the characters on the current line. A line that does
// not fit into the box any more is dropped, and rendering stops there.
bool TextRenderBase::commitLine() {
  if (m_overflow && !m_options.ignoreOverY) return false;

  int right = 0;
  for (const auto &unit : m_line) {
    m_lineSize = std::max(m_lineSize, unit.height);
    right = std::max(right, unit.x + unit.width);
  }
  if (m_line.empty()) return true;

  if (m_boxHeight > 0 && m_y + m_lineSize > m_boxHeight) {
    m_overflow = true;
    if (!m_options.ignoreOverY) {
      m_line.clear();
      return false;
    }
  }

  int offset = 0;
  if (m_state.align >= 0 && m_boxWidth > right) {
    offset = m_boxWidth - right;
    if (m_state.align == 0) offset /= 2;
  }
  for (auto &unit : m_line) {
    for (auto &ch : unit.chars) {
      ch.x += unit.x + offset;
      ch.y = m_y + m_lineSize - ch.size;
      m_characters.push_back(std::move(ch));
    }
  }
  m_line.clear();
  m_hanging = 0;
  m_wordStart = 0;
  m_lastWasSpace = false;
  return true;
}

bool TextRenderBase::breakLine() {
  if (!finishGroup() || !commitLine()) return false;
  m_y += m_lineSize + getEffectiveLineSpacing();
  m_x = m_indent;
  m_hanging = 0;
  m_wordStart = 0;
  m_lastWasSpace = false;
  ++m_lineCount;
  m_lineSize = scaled(std::max(m_default.lineSize, m_default.fontSize));
  return true;
}

void TextRenderBase::setRenderSize(int width, int height) {
  m_boxWidth = width;
  m_boxHeight = height;
  clear();
}

void TextRenderBase::setDefault(tTJSVariant defaultSettings) {
  m_default.deserialize(defaultSettings);
}

void TextRenderBase::setOption(tTJSVariant options) {
  m_options.deserialize(options);
}

tTJSVariant TextRenderBase::getCharacters(int start, int end) {
  auto array = TJSCreateArrayObject();

  if ((end < start) || (start == 0 && end == 0)) {
    for (size_t i = 0, cnt = m_characters.size(); i < cnt; ++i) {
      auto ch = m_characters[i].serialize();
      array->PropSetByNum(TJS_MEMBERENSURE, (tjs_int)i, &ch, array);
    }
  }

  auto res = tTJSVariant(array, array);
  array->Release();
  return res;
}

void TextRenderBase::clear() {
  m_characters.clear();
  m_line.clear();
  m_linkNames.clear();
  m_keyWait.clear();
  m_currentLinkIndex = -1;
  m_time = m_syncTime = 0;
  m_syncIndex = 0;
  m_overflow = false;
  m_x = 0;
  m_y = 0;
  m_indent = 0;
  m_hanging = 0;
  m_wordStart = 0;
  m_lastWasSpace = false;
  m_lineCount = 0;
  m_valigned = 0;
  m_ruby.clear();
  m_rubyRemaining = 0;
  m_group = Unit();
  m_bracketDepth = 0;
  resetStyle();
}

void TextRenderBase::done() {
  finishGroup();
  commitLine();
  if (m_state.valign >= 0 && m_boxHeight > 0 && m_valigned < m_characters.size()) {
    int bottom = 0;
    for (const auto &ch : m_characters) bottom = std::max(bottom, ch.y + ch.size);
    int offset = m_boxHeight - bottom;
    if (m_state.valign == 0) offset /= 2;
    if (offset > 0) {
      for (size_t i = m_valigned; i < m_characters.size(); ++i) {
        m_characters[i].y += offset;
      }
    }
  }
  m_valigned = m_characters.size();
}

void TextRenderBase::resetStyle() {
  m_state = m_default;
  m_fontDirty = true;
  updateLineSize();
}

void TextRenderBase::resetFont() {
  const TextRenderState style = m_state;
  m_state = m_default;
  m_state.lineSpacing = style.lineSpacing;
  m_state.pitch = style.pitch;
  m_state.lineSize = style.lineSize;
  m_state.align = style.align;
  m_state.valign = style.valign;
  m_fontDirty = true;
}

tTJSVariant TextRenderBase::getKeyWait() {
  auto array = TJSCreateArrayObject();
  for (size_t i = 0; i < m_keyWait.size(); ++i) {
    auto dict = TJSCreateDictionaryObject();
    tTJSVariant pos(static_cast<tjs_int>(m_keyWait[i].pos));
    tTJSVariant time(static_cast<tjs_int>(m_keyWait[i].time));
    dict->PropSet(TJS_MEMBERENSURE, TJS_W("pos"), nullptr, &pos, dict);
    dict->PropSet(TJS_MEMBERENSURE, TJS_W("time"), nullptr, &time, dict);
    tTJSVariant v(dict, dict);
    dict->Release();
    array->PropSetByNum(TJS_MEMBERENSURE, static_cast<tjs_int>(i), &v, array);
  }
  auto res = tTJSVariant(array, array);
  array->Release();
  return res;
}

tTJSVariant TextRenderBase::get_renderText() const {
  tjs_ustring out;
  int prevY = 0;
  bool first = true;
  for (const auto &ch : m_characters) {
    if (!first && ch.y > prevY) {
      out += '\n';
    }
    out += ch.text;
    prevY = ch.y;
    first = false;
  }
  return tTJSVariant(ttstr(out.c_str()));
}

int TextRenderBase::calcShowCount(int elapsed) {
  int count = 0;
  while (count < static_cast<int>(m_characters.size()) &&
         m_characters[count].delay <= elapsed) {
    ++count;
  }
  return count;
}

int TextRenderBase::resolveLinkIndex(const tTJSVariant &index) const {
  if (index.Type() == tvtInteger || index.Type() == tvtReal) {
    int idx = static_cast<int>((tjs_int)index);
    return (idx >= 0 && idx < static_cast<int>(m_linkNames.size())) ? idx : -1;
  }
  if (index.Type() == tvtString) {
    const tjs_char *s = index.GetString();
    if (s) {
      tjs_ustring target(s);
      for (size_t i = 0; i < m_linkNames.size(); ++i) {
        if (m_linkNames[i] == target) return static_cast<int>(i);
      }
    }
  }
  return -1;
}

std::vector<TextRenderBase::LinkRect> TextRenderBase::computeLinkRects(int idx) const {
  std::vector<LinkRect> rects;
  if (idx < 0 || idx >= static_cast<int>(m_linkNames.size())) return rects;
  for (const auto &ch : m_characters) {
    if (ch.linkIndex != idx) continue;
    int rLeft = ch.x;
    int rTop = ch.y;
    int rRight = ch.x + std::max(ch.cw, 0);
    int rBottom = ch.y + std::max(ch.size, 0);
    if (!rects.empty() && rects.back().top == rTop) {
      auto &cur = rects.back();
      int curRight = std::max(cur.left + cur.width, rRight);
      int curBottom = std::max(cur.top + cur.height, rBottom);
      cur.left = std::min(cur.left, rLeft);
      cur.width = curRight - cur.left;
      cur.height = curBottom - cur.top;
    } else {
      rects.push_back({rLeft, rTop, std::max(0, rRight - rLeft), std::max(0, rBottom - rTop)});
    }
  }
  return rects;
}

tTJSVariant TextRenderBase::getLinkNames() {
  iTJSDispatch2 *ary = TJSCreateArrayObject();
  for (size_t i = 0; i < m_linkNames.size(); ++i) {
    tTJSVariant v(ttstr(m_linkNames[i].c_str()));
    ary->PropSetByNum(TJS_MEMBERENSURE, static_cast<tjs_int>(i), &v, ary);
  }
  tTJSVariant result(ary, ary);
  ary->Release();
  return result;
}

tTJSVariant TextRenderBase::getLinkRects(tTJSVariant index) {
  iTJSDispatch2 *ary = TJSCreateArrayObject();
  int idx = resolveLinkIndex(index);
  auto rects = computeLinkRects(idx);
  for (size_t i = 0; i < rects.size(); ++i) {
    iTJSDispatch2 *dict = TJSCreateDictionaryObject();
    const auto &r = rects[i];
    { tTJSVariant v(static_cast<tjs_int>(r.left)); dict->PropSet(TJS_MEMBERENSURE, TJS_W("left"), nullptr, &v, dict); }
    { tTJSVariant v(static_cast<tjs_int>(r.top)); dict->PropSet(TJS_MEMBERENSURE, TJS_W("top"), nullptr, &v, dict); }
    { tTJSVariant v(static_cast<tjs_int>(r.width)); dict->PropSet(TJS_MEMBERENSURE, TJS_W("width"), nullptr, &v, dict); }
    { tTJSVariant v(static_cast<tjs_int>(r.height)); dict->PropSet(TJS_MEMBERENSURE, TJS_W("height"), nullptr, &v, dict); }
    tTJSVariant dv(dict, dict);
    ary->PropSetByNum(TJS_MEMBERENSURE, static_cast<tjs_int>(i), &dv, ary);
    dict->Release();
  }
  tTJSVariant result(ary, ary);
  ary->Release();
  return result;
}

bool TextRenderBase::isLinkContains(tTJSVariant index, int x, int y) {
  int idx = resolveLinkIndex(index);
  auto rects = computeLinkRects(idx);
  for (const auto &r : rects) {
    if (x >= r.left && x < r.left + r.width && y >= r.top && y < r.top + r.height) {
      return true;
    }
  }
  return false;
}

tTJSVariant TextRenderBase::getLinkOfPosition(int x, int y) {
  for (size_t i = 0; i < m_linkNames.size(); ++i) {
    auto rects = computeLinkRects(static_cast<int>(i));
    for (const auto &r : rects) {
      if (x >= r.left && x < r.left + r.width && y >= r.top && y < r.top + r.height) {
        return tTJSVariant(ttstr(m_linkNames[i].c_str()));
      }
    }
  }
  return tTJSVariant();
}

tTJSVariant TextRenderBase::renderText(tTJSString text) {
  clear();
  render(text, 0, 0, 0, false);
  done();
  return getCharacters(0, 0);
}

TextRenderBase::RenderBounds TextRenderBase::getRenderedBounds() const {
  RenderBounds bounds{0, 0, 0, 0};
  bool hasCharacter = false;

  auto accumulate = [&](const CharacterInfo &character) {
    const int left = character.x;
    const int top = character.y;
    const int right = character.x + std::max(character.cw, 0);
    const int bottom = character.y + std::max(character.size, 0);
    if (!hasCharacter) {
      bounds = {left, top, right, bottom};
      hasCharacter = true;
      return;
    }
    bounds.left = std::min(bounds.left, left);
    bounds.top = std::min(bounds.top, top);
    bounds.right = std::max(bounds.right, right);
    bounds.bottom = std::max(bounds.bottom, bottom);
  };

  for (const auto &character : m_characters) accumulate(character);

  if (!hasCharacter) {
    bounds.right = std::max(m_boxWidth, 0);
    bounds.bottom = std::max(m_boxHeight, 0);
  }

  return bounds;
}

tTJSVariant TextRenderBase::getRect() {
  const auto bounds = getRenderedBounds();
  iTJSDispatch2 *rect = TVPCreateRectObject(bounds.left, bounds.top,
                                            bounds.right, bounds.bottom);
  tTJSVariant result(rect, rect);
  rect->Release();
  return result;
}

NCB_REGISTER_CLASS(TextRenderBase) {
  Constructor();

  NCB_METHOD_RAW_CALLBACK(render, &TextRenderBase::renderCallback, 0);
  NCB_METHOD(setRenderSize);
  NCB_METHOD(setDefault);
  NCB_METHOD(setOption);
  NCB_METHOD(getCharacters);
  NCB_METHOD(clear);
  NCB_METHOD(done);

  NCB_METHOD(getKeyWait);
  NCB_METHOD(calcShowCount);
  NCB_METHOD_RAW_CALLBACK(renderText, &TextRenderBase::renderTextCallback, 0);
  NCB_METHOD(setFont);
  NCB_METHOD(resetStyle);
  NCB_METHOD(resetFont);
  NCB_METHOD(newline);
  NCB_METHOD(setFontScale);
  NCB_METHOD(getRect);
  NCB_METHOD(getLinkNames);
  NCB_METHOD(getLinkRects);
  NCB_METHOD(isLinkContains);
  NCB_METHOD(getLinkOfPosition);

  NCB_PROPERTY_RO(renderOver, get_renderOver);
  NCB_PROPERTY_RO(renderDelay, get_renderDelay);
  NCB_PROPERTY_RO(renderCount, get_renderCount);
  NCB_PROPERTY_RO(renderLines, get_renderLines);
  NCB_PROPERTY_RO(renderText, get_renderText);

  property_delegate(vertical);
  property_delegate(bold);
  property_delegate(italic);
  property_delegate(face);
  property_delegate(fontSize);
  property_delegate(chColor);
  property_delegate(rubySize);
  property_delegate(rubyOffset);
  property_delegate(shadow);
  property_delegate(shadowColor);
  property_delegate(edge);
  property_delegate(edgeColor);
  property_delegate(lineSpacing);
  property_delegate(pitch);
  property_delegate(lineSize);

  property_delegate(defaultBold);
  property_delegate(defaultItalic);
  property_delegate(defaultFace);
  property_delegate(defaultFontSize);
  property_delegate(defaultChColor);
  property_delegate(defaultRubySize);
  property_delegate(defaultRubyOffset);
  property_delegate(defaultShadow);
  property_delegate(defaultShadowColor);
  property_delegate(defaultEdge);
  property_delegate(defaultEdgeColor);
  property_delegate(defaultLineSpacing);
  property_delegate(defaultPitch);
  property_delegate(defaultLineSize);
  property_delegate(align);
  property_delegate(defaultAlign);
  property_delegate(defaultValign);
  property_delegate(defaultBigFontSize);
  property_delegate(defaultSmallFontSize);

  NCB_PROPERTY(fontScale, get_fontScale, set_fontScale);
  NCB_PROPERTY_RO(renderLeft, get_renderLeft);
  NCB_PROPERTY_RO(renderTop, get_renderTop);
  NCB_PROPERTY_RO(renderWidth, get_renderWidth);
  NCB_PROPERTY_RO(renderHeight, get_renderHeight);
  NCB_PROPERTY_RO(renderRight, get_renderRight);
  NCB_PROPERTY_RO(renderBottom, get_renderBottom);
};
