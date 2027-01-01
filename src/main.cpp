#include <SDL.h>
#include <SDL_opengles2.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2ext.h>

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_opengl3.h"

#include <wpe/webkit.h>
#include <wpe/fdo.h>
#include <wpe/fdo-egl.h>
#include <wpe/unstable/fdo-shm.h>
#include <wpe/unstable/fdo-dmabuf.h>
#include <gbm.h>
#include <drm/drm_fourcc.h>
#include <wayland-server.h>
#include <libsoup/soup.h>
#include <gdk-pixbuf/gdk-pixbuf.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <execinfo.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <dlfcn.h>
#include <fcntl.h>
#include <linux/input.h>
#include <malloc.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

constexpr const char* kAppVersion = "0.0.8";

// Dynamic dual-panel geometry (panel adapts to RG DS 640x480 and RG DS+ 1024x768; WPE viewport fixed at 640x480 with GPU GL_LINEAR upscale)
int g_panelW = 640;
int g_panelH = 480;
constexpr int g_webW = 640;
constexpr int g_webH = 480;
int g_totalW = 1280;
float g_uiScale = 1.0f;
bool g_dualWindows = false;
bool g_swapScreens = false;
constexpr int kFavSize = 24;
constexpr int kAvatarSize = 64;

inline float Sx(float v) { return v * g_uiScale; }
inline int32_t PanelToWebX(float x) {
    float sx = static_cast<float>(g_webW) / std::max(1.0f, static_cast<float>(g_panelW));
    return static_cast<int32_t>(std::clamp(x * sx, 0.0f, static_cast<float>(g_webW - 1)));
}
inline int32_t PanelToWebY(float y) {
    float sy = static_cast<float>(g_webH) / std::max(1.0f, static_cast<float>(g_panelH));
    return static_cast<int32_t>(std::clamp(y * sy, 0.0f, static_cast<float>(g_webH - 1)));
}

inline void EvalJs(WebKitWebView* view, const char* js) {
    if (!view || !js) return;
    webkit_web_view_evaluate_javascript(view, js, -1, nullptr, nullptr, nullptr, nullptr, nullptr);
}

// Standard Safari 18.4 / WebKit 605.1.15 UAs: honest WebKit engine for Cloudflare + 100% compatible with YouTube Live Chat!
constexpr const char* kMobileUserAgent =
    "Mozilla/5.0 (iPhone; CPU iPhone OS 18_4 like Mac OS X) AppleWebKit/605.1.15 "
    "(KHTML, like Gecko) Version/18.4 Mobile/15E148 Safari/604.1";

constexpr const char* kDesktopUserAgent =
    "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 "
    "(KHTML, like Gecko) Version/18.4 Safari/605.1.15";

// Honest Linux aarch64 WebKit UAs for YouTube (matches navigator.platform + Panfrost WebGL, avoiding 60s BotGuard/SABR cutoff)
constexpr const char* kYtMobileUserAgent =
    "Mozilla/5.0 (Linux; U; Linux aarch64) AppleWebKit/605.1.15 "
    "(KHTML, like Gecko) Version/18.4 Mobile Safari/605.1.15";

constexpr const char* kYtDesktopUserAgent =
    "Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/605.1.15 "
    "(KHTML, like Gecko) Version/18.4 Safari/605.1.15";

constexpr const char* kTvUserAgent =
    "Mozilla/5.0 (SMART-TV; Linux; Tizen 6.5) AppleWebKit/605.1.15 "
    "(KHTML, like Gecko) Version/18.4 TV Safari/605.1.15";

enum class DebugUaMode { Auto = 0, Linux = 1, Safari = 2, Tv = 3 };

static const char* SelectUserAgentForUrl(bool mobile, const std::string& u, DebugUaMode uaMode = DebugUaMode::Auto) {
    if (uaMode == DebugUaMode::Linux)  return mobile ? kYtMobileUserAgent : kYtDesktopUserAgent;
    if (uaMode == DebugUaMode::Safari) return mobile ? kMobileUserAgent   : kDesktopUserAgent;
    if (uaMode == DebugUaMode::Tv)     return kTvUserAgent;
    const bool isYt = (u.find("youtube.com") != std::string::npos || u.find("youtu.be") != std::string::npos);
    if (isYt) return mobile ? kYtMobileUserAgent : kYtDesktopUserAgent;
    return mobile ? kMobileUserAgent : kDesktopUserAgent;
}

// Native WebKit Content Blocker JSON rules — Turbo Blocker (NO regex disjunctions like (a|b))
constexpr const char* kAdBlockRulesJson = R"JSON([
  {"trigger":{"url-filter":".*doubleclick\\.net.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*googlesyndication\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*googleadservices\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*adservice\\.google\\..*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*pagead2\\.googlesyndication\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*google-analytics\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*googletagmanager\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*googletagservices\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*taboola\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*outbrain\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*amazon-adsystem\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*criteo\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*criteo\\.net.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*adnxs\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*pubmatic\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*rubiconproject\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*openx\\.net.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*scorecardresearch\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*imrworldwide\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*comscore\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*popads\\.net.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*propellerads\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*adsterra\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*exoclick\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*juicyads\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*trafficjunky\\.net.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*mgid\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*revcontent\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*adform\\.net.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*smartadserver\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*teads\\.tv.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*media\\.net.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*medianet\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*yieldmo\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*sharethrough\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*triplelift\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*3lift\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*casalemedia\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*indexexchange\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*bidswitch\\.net.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*adsrvr\\.org.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*moatads\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*adsafeprotected\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*zedo\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*sentry\\.io.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*bugsnag\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*rollbar\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*logrocket\\.io.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*logrocket\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*segment\\.io.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*segment\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*amplitude\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*mixpanel\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*heapanalytics\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*hotjar\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*fullstory\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*mouseflow\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*luckyorange\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*crazyegg\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*clarity\\.ms.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*newrelic\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*nr-data\\.net.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*datadoghq\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*appsflyer\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*adjust\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*braze\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*onesignal\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*hs-scripts\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*hs-analytics\\.net.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*omtrdc\\.net.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*demdex\\.net.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*krxd\\.net.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*bluekai\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*chartbeat\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*parsely\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*onetrust\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*cookielaw\\.org.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*cookiebot\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*quantcast\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*quantserve\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*didomi\\.io.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*trustarc\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*usercentrics\\.eu.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*connect\\.facebook\\.net/signals.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*ads\\.youtube\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*youtube\\.com/api/stats/ads.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*play\\.google\\.com/log.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*cdn\\.discordapp\\.com/stickers/.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*cdn\\.discordapp\\.com/soundboard-sounds/.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*cdn\\.discordapp\\.com/role-icons/.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*analytics\\.tiktok\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*bat\\.bing\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*mc\\.yandex\\.ru.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*posthog\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*optimizely\\.com.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*clevertap\\.com.*"},"action":{"type":"block"}}
])JSON";

constexpr const char* kAdBlockCss = R"CSS(
  ytm-promoted-sparkles-web-renderer,
  ytm-promoted-video-renderer,
  ytm-companion-slot,
  ytm-ad-slot-renderer,
  .ad-showing .ytp-ad-overlay-container,
  .adsbygoogle,
  ins.adsbygoogle,
  [id^="google_ads_iframe"],
  [class*="sponsored-ad"],
  #onetrust-consent-sdk,
  #CybotCookiebotDialog,
  #didomi-host,
  .qc-cmp2-container {
    display: none !important;
  }
)CSS";

constexpr const char* kYtAdCleanJs = R"JS(
(function() {
  if (location.hostname.indexOf('youtube.com') === -1 && location.hostname.indexOf('youtu.be') === -1) return;
  if (window.__bananaYtAdClean) return;
  window.__bananaYtAdClean = true;
  function stripAdsObj(obj) {
    if (!obj || typeof obj !== 'object') return obj;
    try {
      if (obj.adPlacements) obj.adPlacements = [];
      if (obj.playerAds) obj.playerAds = [];
      if (obj.adSlots) obj.adSlots = [];
      if (obj.adBreakHeartbeatParams) delete obj.adBreakHeartbeatParams;
    } catch (e) {}
    return obj;
  }
  try {
    var origParse = JSON.parse;
    JSON.parse = function(text, reviver) {
      var res = origParse.call(this, text, reviver);
      if (res && typeof res === 'object' && (res.adPlacements || res.playerAds || res.adSlots)) {
        stripAdsObj(res);
      }
      return res;
    };
  } catch (e) {}
  try {
    if (window.ytInitialPlayerResponse) stripAdsObj(window.ytInitialPlayerResponse);
    var _ytInit = undefined;
    Object.defineProperty(window, 'ytInitialPlayerResponse', {
      configurable: true,
      get: function() { return _ytInit; },
      set: function(v) { _ytInit = stripAdsObj(v); }
    });
  } catch (e) {}
})();
)JS";

constexpr const char* kAdBlockJs = R"JS(
(function() {
  if (window.__bananaAdSkipInstalled) return;
  window.__bananaAdSkipInstalled = true;
  if (location.hostname.indexOf('youtube.com') !== -1) {
    setInterval(function() {
      var skip = document.querySelector('.ytp-ad-skip-button, .ytp-ad-skip-button-modern, .ytp-skip-ad-button');
      if (skip) { try { skip.click(); } catch(e) {} }
      var player = document.querySelector('.html5-video-player');
      var v = document.querySelector('video');
      if (player && player.classList.contains('ad-showing')) {
        if (v) {
          if (!v.muted) window.__bananaAdMuted = true;
          v.muted = true;
        }
      } else if (v && window.__bananaAdMuted) {
        window.__bananaAdMuted = false;
        v.muted = false;
        if (v.volume === 0) v.volume = 1;
      }
    }, 500);
  }
})();
)JS";

// Global scroll-behavior normalization (safe for React/Discord virtualized lists: NO universal '*' or animation-duration overrides!)
constexpr const char* kGlobalAnimDisableCss = R"CSS(
  html, body {
    scroll-behavior: auto !important;
  }
)CSS";

// Optional Performance / Lite Mode CSS (safe for React/Discord: tag-based only, NO universal '*' or animation-duration overrides!)
constexpr const char* kLiteModeCss = R"CSS(
  html, body {
    scroll-behavior: auto !important;
  }
  div, section, article, aside, nav, header, footer, main, dialog,
  form, ul, li, button, a, span, figure, canvas, img {
    backdrop-filter: none !important;
    -webkit-backdrop-filter: none !important;
    box-shadow: none !important;
    text-shadow: none !important;
  }
  #cinematics, ytd-watch-flexy #cinematics, .ytd-watch-flexy #cinematics {
    display: none !important;
  }
  .backdrop, .modal-backdrop, .popup, .btn-menu, .bubble-content,
  canvas.thumbnail, img.thumbnail, ytm-mobile-topbar-renderer, #masthead-container {
    filter: none !important;
    -webkit-filter: none !important;
    backdrop-filter: none !important;
    -webkit-backdrop-filter: none !important;
  }
)CSS";

// Auto-captures logged-in Google/YouTube/Gmail avatar URL (no OAuth or credentials needed!)
constexpr const char* kAvatarGrabJs = R"JS(
(function() {
  var h = location.hostname || '';
  if (h.indexOf('google.com') === -1 && h.indexOf('youtube.com') === -1) return;
  if (window.__bananaAvatarInstalled) return;
  window.__bananaAvatarInstalled = true;
  var sent = false;
  function isAvatarHost(u) {
    return u && u.indexOf('https://') === 0 && (
      u.indexOf('googleusercontent.com') !== -1 ||
      u.indexOf('yt3.ggpht.com') !== -1
    );
  }
  function postUrl(u) {
    if (sent || !isAvatarHost(u)) return false;
    sent = true;
    window.webkit.messageHandlers.bananaAvatar.postMessage(u);
    return true;
  }
  function scanContainer(root) {
    if (!root) return false;
    var imgs = root.querySelectorAll('img');
    for (var i = 0; i < imgs.length; i++) {
      var u = imgs[i].currentSrc || imgs[i].src || '';
      if (postUrl(u)) return true;
    }
    var svgImgs = root.querySelectorAll('image');
    for (var j = 0; j < svgImgs.length; j++) {
      var href = svgImgs[j].getAttribute('href') || svgImgs[j].getAttribute('xlink:href') || '';
      if (postUrl(href)) return true;
    }
    var bgEls = root.querySelectorAll('[style*="googleusercontent"], [style*="ggpht"]');
    for (var k = 0; k < bgEls.length; k++) {
      var st = bgEls[k].getAttribute('style') || '';
      var m = st.match(/https:\/\/[^"')\s]+/);
      if (m && postUrl(m[0])) return true;
    }
    return false;
  }
  function tryGrab() {
    if (sent || !window.webkit || !window.webkit.messageHandlers || !window.webkit.messageHandlers.bananaAvatar) return false;
    var direct = [
      'img[src*="lh3.googleusercontent.com/ogw/"]',
      '#avatar-btn img',
      'ytm-topbar-menu-button-renderer img',
      'button.topbar-menu-button-avatar-button img',
      'ytm-pivot-bar-item-renderer img',
      '.pivot-bar-item-tab img'
    ];
    for (var i = 0; i < direct.length; i++) {
      var el = document.querySelector(direct[i]);
      if (el && postUrl(el.currentSrc || el.src)) return true;
    }
    var roots = [
      document.querySelector('#gb'),
      document.querySelector('header'),
      document.querySelector('ytd-masthead'),
      document.querySelector('ytm-mobile-topbar-renderer'),
      document.querySelector('ytm-pivot-bar-renderer')
    ];
    for (var r = 0; r < roots.length; r++) {
      if (scanContainer(roots[r])) return true;
    }
    return false;
  }
  if (!tryGrab()) {
    setTimeout(tryGrab, 1500);
    setTimeout(tryGrab, 4000);
    setTimeout(tryGrab, 8000);
  }
  window.addEventListener('yt-navigate-finish', function() { setTimeout(tryGrab, 800); });
})();
)JS";

// Lightweight 4K Image Resolution Limiter (zero CPU canvas re-encoding! Lazy-load + <img/source srcset> & CDN downsizing)
std::string BuildImageOptJs(int maxW) {
    char buf[5120];
    std::snprintf(buf, sizeof(buf), R"JS(
(function() {
  var h = location.hostname || '';
  if (h.indexOf('cloudflare.com') !== -1 || h.indexOf('challenges.') !== -1) return;
  if (window.__bananaImgOptInstalled) return;
  window.__bananaImgOptInstalled = true;
  var MAX_W = %d;

  function trimSrcset(el) {
    if (!el || !el.srcset || el.__bSrcsetDone) return;
    el.__bSrcsetDone = true;
    var parts = el.srcset.split(',').map(function(s) { return s.trim(); }).filter(Boolean);
    var small = parts.filter(function(p) {
      var m = p.match(/\s+(\d+)w$/);
      if (m) return parseInt(m[1], 10) <= MAX_W;
      var mx = p.match(/\s+(\d+(?:\.\d+)?)x$/);
      if (mx) return parseFloat(mx[1]) <= 1.2;
      return true;
    });
    if (small.length === 0) {
      var best = null, bestW = 1e9;
      for (var i = 0; i < parts.length; i++) {
        var mm = parts[i].match(/\s+(\d+)w$/);
        if (mm) {
          var w = parseInt(mm[1], 10);
          if (w < bestW) { bestW = w; best = parts[i]; }
        }
      }
      if (best && parts.length > 1) el.srcset = best;
      else if (parts.length > 1) el.srcset = parts[0];
    } else if (small.length < parts.length) {
      el.srcset = small.join(', ');
    }
  }

  function trimCdnUrl(img) {
    if (!img.src || img.__bUrlDone) return;
    img.__bUrlDone = true;
    var s = img.src;
    if (s.indexOf('i.ytimg.com/') !== -1 &&
        (s.indexOf('maxresdefault') !== -1 || s.indexOf('/sddefault') !== -1 || s.indexOf('/hqdefault') !== -1)) {
      img.src = s.replace('maxresdefault', 'mqdefault').replace('/sddefault', '/mqdefault').replace('/hqdefault', '/mqdefault');
    } else if (s.indexOf('media.discordapp.net/') !== -1 && s.indexOf('width=') !== -1) {
      var wm = s.match(/[?&]width=(\d+)/);
      var hm = s.match(/[?&]height=(\d+)/);
      if (wm) {
        var ow = parseInt(wm[1], 10);
        if (ow > MAX_W) {
          var nw = MAX_W;
          var out = s.replace(/([?&]width=)\d+/, '$1' + nw);
          if (hm) {
            var nh = Math.max(1, Math.round(parseInt(hm[1], 10) * nw / ow));
            out = out.replace(/([?&]height=)\d+/, '$1' + nh);
          }
          img.src = out;
        }
      }
    } else if (s.indexOf('alicdn.com/') !== -1) {
      var am = s.match(/_(\d+)x(\d+)/);
      if (am && parseInt(am[1], 10) > MAX_W) {
        img.src = s.replace(/_(\d+)x(\d+)/, '_' + MAX_W + 'x' + MAX_W);
      }
    } else if (s.indexOf('static.nike.com/') !== -1 || s.indexOf('wp.com/') !== -1 ||
               s.indexOf('shopify.com/') !== -1 || s.indexOf('imgix.net/') !== -1 ||
               s.indexOf('unsplash.com/') !== -1) {
      var qm = s.match(/([?&](?:w|width)=)(\d+)/);
      if (qm && parseInt(qm[2], 10) > MAX_W) {
        img.src = s.replace(/([?&](?:w|width)=)\d+/, '$1' + MAX_W);
      }
    }
  }

  function processImg(img) {
    if (!img || img.tagName !== 'IMG') return;
    if (!img.loading) img.loading = 'lazy';
    img.decoding = 'async';
    trimSrcset(img);
    trimCdnUrl(img);
  }

  function processSource(srcEl) {
    if (!srcEl || srcEl.tagName !== 'SOURCE') return;
    trimSrcset(srcEl);
  }

  function scanNode(node) {
    if (!node || node.nodeType !== 1) return;
    if (node.tagName === 'IMG') {
      processImg(node);
    } else if (node.tagName === 'SOURCE') {
      processSource(node);
    } else if (node.getElementsByTagName) {
      var srcs = node.getElementsByTagName('source');
      for (var s = 0; s < srcs.length; s++) processSource(srcs[s]);
      var imgs = node.getElementsByTagName('img');
      for (var i = 0; i < imgs.length; i++) processImg(imgs[i]);
    }
  }
  function startObserver() {
    scanNode(document.documentElement);
    if (typeof MutationObserver === 'undefined' || !document.documentElement || window.__bananaImgObsStarted) return;
    window.__bananaImgObsStarted = true;
    var pending = [];
    var scanTimer = 0;
    function flushPending() {
      scanTimer = 0;
      var batch = pending;
      pending = [];
      for (var i = 0; i < batch.length; i++) scanNode(batch[i]);
    }
    new MutationObserver(function(muts) {
      for (var i = 0; i < muts.length; i++) {
        var added = muts[i].addedNodes;
        for (var j = 0; j < added.length; j++) {
          if (added[j] && added[j].nodeType === 1) pending.push(added[j]);
        }
      }
      if (pending.length > 0 && !scanTimer) {
        scanTimer = setTimeout(flushPending, 450);
      }
    }).observe(document.documentElement, { childList: true, subtree: true });
  }
  scanNode(document.documentElement);
  if (document.readyState === 'complete') {
    setTimeout(startObserver, 900);
  } else {
    window.addEventListener('load', function() { setTimeout(startObserver, 400); }, { once: true });
  }
})();
)JS", maxW);
    return buf;
}

// Rock-solid Banana Viewport Fullscreen CSS (fills 100vw x 100vh without triggering flaky WPE native fullscreen / GStreamer stalls!)
constexpr const char* kBaseUxCss = R"CSS(
  html, body, video, #player, .html5-video-player { touch-action: manipulation; }
  /* Hide the oversized native page scrollbar (scrolling is done via stick / trackpad) */
  html { scrollbar-width: none !important; }
  ::-webkit-scrollbar { display: none !important; width: 0 !important; height: 0 !important; background: transparent !important; }

  :fullscreen, :-webkit-full-screen {
    background: #000 !important;
    width: 100vw !important;
    height: 100vh !important;
    max-width: 100vw !important;
    max-height: 100vh !important;
    margin: 0 !important;
    padding: 0 !important;
    overflow: hidden !important;
  }
  :fullscreen::backdrop, :-webkit-full-screen::backdrop {
    background: #000 !important;
  }
  html.banana-fs-active, html.banana-fs-active body {
    background: #000 !important;
    overflow: hidden !important;
    margin: 0 !important;
    padding: 0 !important;
    width: 100vw !important;
    height: 100vh !important;
  }
  html.banana-fs-active ytm-mobile-topbar-renderer,
  html.banana-fs-active .mobile-topbar-header,
  html.banana-fs-active ytm-watch-below-the-player,
  html.banana-fs-active ytm-item-section-renderer,
  html.banana-fs-active ytm-single-column-watch-next-results-renderer,
  html.banana-fs-active #below,
  html.banana-fs-active #secondary,
  html.banana-fs-active #comments,
  html.banana-fs-active #masthead-container,
  html.banana-fs-active tp-yt-app-drawer {
    display: none !important;
  }
  /* Pin YouTube Desktop & Mobile player cleanly to full viewport without recreating the video element */
  html.banana-fs-active #player-container-id,
  html.banana-fs-active #movie_player,
  html.banana-fs-active .html5-video-player {
    position: fixed !important;
    left: 0 !important;
    top: 0 !important;
    right: 0 !important;
    bottom: 0 !important;
    width: 100vw !important;
    height: 100vh !important;
    max-width: 100vw !important;
    max-height: 100vh !important;
    margin: 0 !important;
    padding: 0 !important;
    background: #000 !important;
    overflow: hidden !important;
    z-index: 2147483640 !important;
  }
  html.banana-fs-active .html5-video-container {
    position: absolute !important;
    left: 0 !important;
    top: 0 !important;
    width: 100% !important;
    height: 100% !important;
    background: #000 !important;
    overflow: hidden !important;
  }
  /* Always keep YouTube mobile & desktop controls + subtitles ABOVE the scaled video! */
  html.banana-fs-active #player-control-container,
  html.banana-fs-active #player-control-overlay,
  html.banana-fs-active .player-controls-content,
  html.banana-fs-active .ytp-chrome-bottom,
  html.banana-fs-active .ytp-chrome-top,
  html.banana-fs-active .ytp-caption-window-container,
  html.banana-fs-active .caption-window {
    z-index: 2147483647 !important;
  }
  html.banana-fs-active .ytp-chrome-bottom {
    width: calc(100vw - 24px) !important;
    left: 12px !important;
  }
  html.banana-yt-hide-controls ytm-custom-control,
  html.banana-yt-hide-controls #player-control-overlay,
  html.banana-yt-hide-controls .player-controls-background,
  html.banana-yt-hide-controls .player-controls-content {
    opacity: 0 !important;
    pointer-events: none !important;
    transition: opacity 0.22s ease !important;
  }
)CSS";

constexpr const char* kBaseUxJs = R"JS(
(function() {
  if (window.__bananaUxFixInstalled) return;
  window.__bananaUxFixInstalled = true;
  window.__bananaAspectMode = window.__bananaAspectMode || 'fit';
  window.__bananaFsFlag = false;

  function notifyHostFs(on) {
    try {
      if (window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.bananaFs) {
        window.webkit.messageHandlers.bananaFs.postMessage(on ? '1' : '0');
      }
    } catch (e) {}
  }

  function isFsNow() {
    return !!(window.__bananaFsFlag || document.fullscreenElement || document.webkitFullscreenElement);
  }

  function restoreVideoOverrides(v) {
    var shouldResume = !!(v.__bananaWasPlayingBeforeExit || (!v.paused && !v.ended));
    delete v.__bananaWasPlayingBeforeExit;
    if (typeof v.__bananaOrigStyle === 'string') {
      v.setAttribute('style', v.__bananaOrigStyle);
    } else {
      v.removeAttribute('style');
    }
    delete v.__bananaOrigStyle;
    function tryResume() {
      if (shouldResume && v.paused && !v.ended) {
        try {
          var p = v.play();
          if (p && p.catch) p.catch(function(){});
        } catch(e) {}
      }
    }
    // Force immediate hardware DMA-BUF video layer repaint + YouTube player relayout + auto-resume if YouTube Desktop paused on exit!
    v.style.opacity = '0.999';
    requestAnimationFrame(function() {
      v.style.removeProperty('opacity');
      try { window.dispatchEvent(new Event('resize')); } catch(e) {}
      tryResume();
    });
    setTimeout(function() {
      try { window.dispatchEvent(new Event('resize')); } catch(e) {}
      tryResume();
    }, 80);
    setTimeout(function() {
      try { window.dispatchEvent(new Event('resize')); } catch(e) {}
      tryResume();
    }, 220);
  }

  function removeFsBackdropAndAncestors() {
    var bd = document.getElementById('banana-fs-backdrop');
    if (bd && bd.parentNode) bd.parentNode.removeChild(bd);
    var ancs = document.querySelectorAll('[data-banana-fs-anc="1"]');
    for (var i = 0; i < ancs.length; i++) {
      var a = ancs[i];
      if (typeof a.__bananaOrigStyle === 'string') a.setAttribute('style', a.__bananaOrigStyle);
      else a.removeAttribute('style');
      delete a.__bananaOrigStyle;
      a.removeAttribute('data-banana-fs-anc');
    }
  }

  function ensureFsBackdropAndAncestors(v) {
    if (!document.getElementById('banana-fs-backdrop') && document.body) {
      var bd = document.createElement('div');
      bd.id = 'banana-fs-backdrop';
      bd.style.cssText = 'position:fixed!important;left:0!important;top:0!important;width:100vw!important;height:100vh!important;background:#000!important;z-index:2147483630!important;pointer-events:none!important;';
      document.body.appendChild(bd);
    }
    var p = v.parentElement;
    while (p && p !== document.body && p !== document.documentElement) {
      if (p.getAttribute('data-banana-fs-anc') !== '1') {
        p.__bananaOrigStyle = p.hasAttribute('style') ? p.getAttribute('style') : null;
        p.setAttribute('data-banana-fs-anc', '1');
      }
      p.style.setProperty('overflow', 'visible', 'important');
      p.style.setProperty('contain', 'none', 'important');
      p.style.setProperty('transform', 'none', 'important');
      p.style.setProperty('filter', 'none', 'important');
      p.style.setProperty('clip-path', 'none', 'important');
      p.style.setProperty('z-index', '2147483635', 'important');
      p = p.parentElement;
    }
  }

  function applyVideoTransform() {
    var fs = isFsNow();
    document.documentElement.classList.toggle('banana-fs-active', fs);
    var videos = document.querySelectorAll('video');
    var mode = window.__bananaAspectMode || 'fit';
    var W = window.innerWidth || 640;
    var H = window.innerHeight || 480;
    var sa = W / H;

    if (!fs) {
      removeFsBackdropAndAncestors();
    }

    for (var i = 0; i < videos.length; i++) {
      var v = videos[i];
      if (!fs) {
        if (v.__bananaStyled) {
          v.__bananaStyled = false;
          restoreVideoOverrides(v);
        }
        continue;
      }
      if (!v.__bananaStyled) {
        v.__bananaOrigStyle = v.hasAttribute('style') ? v.getAttribute('style') : null;
        v.__bananaStyled = true;
      }
      var inYtPlayer = !!(v.closest && v.closest('#player-container-id, #movie_player, .html5-video-player'));
      if (!inYtPlayer) {
        ensureFsBackdropAndAncestors(v);
      }
      var va = (v.videoWidth > 0 && v.videoHeight > 0) ? (v.videoWidth / v.videoHeight) : (16 / 9);
      var bw, bh;
      if (va >= sa) {
        bw = W;
        bh = W / va;
      } else {
        bh = H;
        bw = H * va;
      }
      var left = (W - bw) * 0.5;
      var top = (H - bh) * 0.5;
      var fillRatio = Math.max(W / bw, H / bh);
      var sx = 1.0, sy = 1.0;

      if (mode === '14-9') {
        var s = 1.0 + (fillRatio - 1.0) * 0.50;
        sx = s; sy = s;
      } else if (mode === 'crop') {
        sx = fillRatio; sy = fillRatio;
      } else if (mode === 'stretch') {
        sx = W / bw;
        sy = H / bh;
      }

      v.style.setProperty('position', inYtPlayer ? 'absolute' : 'fixed', 'important');
      if (!inYtPlayer) {
        v.style.setProperty('z-index', '2147483640', 'important');
        v.style.setProperty('background', '#000', 'important');
      }
      v.style.setProperty('left', left.toFixed(1) + 'px', 'important');
      v.style.setProperty('top', top.toFixed(1) + 'px', 'important');
      v.style.setProperty('width', bw.toFixed(1) + 'px', 'important');
      v.style.setProperty('height', bh.toFixed(1) + 'px', 'important');
      v.style.setProperty('margin', '0', 'important');
      v.style.setProperty('object-fit', 'fill', 'important');
      v.style.setProperty('transform-origin', 'center center', 'important');
      if (Math.abs(sx - 1.0) < 0.005 && Math.abs(sy - 1.0) < 0.005) {
        v.style.setProperty('transform', 'none', 'important');
      } else {
        v.style.setProperty('transform', 'scale(' + sx.toFixed(4) + ',' + sy.toFixed(4) + ')', 'important');
      }
    }
  }

  window.__bananaApplyVideoTransform = applyVideoTransform;
  window.__bananaSetAspect = function(mode) {
    window.__bananaAspectMode = mode || 'fit';
    applyVideoTransform();
  };
  window.__bananaSetFs = function(on) {
    window.__bananaFsFlag = !!on;
    applyVideoTransform();
    notifyHostFs(window.__bananaFsFlag);
    if (on) {
      setTimeout(applyVideoTransform, 150);
      setTimeout(applyVideoTransform, 500);
    }
  };
  window.__bananaEnterFs = function() {
    var hasVideo = !!document.querySelector('video');
    if (!hasVideo) return;
    window.__bananaSetFs(true);
  };
  window.__bananaExitFs = function() {
    var vids = document.querySelectorAll('video');
    for (var i = 0; i < vids.length; i++) {
      vids[i].__bananaWasPlayingBeforeExit = (!vids[i].paused && !vids[i].ended);
    }
    window.__bananaFsFlag = false;
    try { if (document.fullscreenElement && document.exitFullscreen) document.exitFullscreen(); } catch(e) {}
    try { if (document.webkitFullscreenElement && document.webkitExitFullscreen) document.webkitExitFullscreen(); } catch(e) {}
    applyVideoTransform();
    notifyHostFs(false);
  };
  window.__bananaToggleFs = function() {
    if (isFsNow()) window.__bananaExitFs();
    else window.__bananaEnterFs();
  };

  // Intercept YouTube's fullscreen button (touch + pointer + click) AND native requestFullscreen / orientation.lock so m.youtube.com NEVER aborts fullscreen after 1s!
  if ((location.hostname || '').indexOf('youtube.com') !== -1) {
    try {
      if (screen && screen.orientation && screen.orientation.lock) {
        screen.orientation.lock = function() { return Promise.resolve(); };
      }
    } catch (e) {}

    var origReqFs = Element.prototype.requestFullscreen;
    var origWebkitReqFs = Element.prototype.webkitRequestFullscreen;
    var bananaReqFs = function() {
      window.__bananaEnterFs();
      return Promise.resolve();
    };
    try {
      if (origReqFs) Element.prototype.requestFullscreen = bananaReqFs;
      if (origWebkitReqFs) Element.prototype.webkitRequestFullscreen = bananaReqFs;
      if (typeof HTMLVideoElement !== 'undefined' && HTMLVideoElement.prototype.webkitEnterFullscreen) {
        HTMLVideoElement.prototype.webkitEnterFullscreen = function() { window.__bananaEnterFs(); };
      }
    } catch (e) {}

    var lastFsToggleMs = 0;
    function handleYtFsEvent(ev) {
      var target = ev.target;
      if (!target || !target.closest) return;
      var fsBtn = target.closest('.ytp-fullscreen-button, button.fullscreen-icon, button[aria-label*="Tela cheia"], button[aria-label*="Full screen"], button[aria-label*="Sair da tela cheia"], button[aria-label*="Exit full screen"]');
      if (fsBtn) {
        ev.preventDefault();
        ev.stopPropagation();
        ev.stopImmediatePropagation();
        if (ev.type === 'touchstart' || ev.type === 'pointerdown') return;
        var now = Date.now();
        if (now - lastFsToggleMs > 320) {
          lastFsToggleMs = now;
          window.__bananaToggleFs();
        }
      }
    }
    document.addEventListener('touchstart', handleYtFsEvent, { capture: true, passive: false });
    document.addEventListener('touchend', handleYtFsEvent, { capture: true, passive: false });
    document.addEventListener('pointerdown', handleYtFsEvent, true);
    document.addEventListener('pointerup', handleYtFsEvent, true);
    document.addEventListener('click', handleYtFsEvent, true);

    // Auto-unmute initial YouTube playback (YouTube forces muted=true on Safari UA assuming gesture block; runs once per video URL so manual mute still works!)
    try {
      var tsNow = Date.now();
      var tsExp = tsNow + 86400000 * 30;
      localStorage.setItem('yt-player-volume', JSON.stringify({data: JSON.stringify({volume: 100, muted: false}), expiration: tsExp, creation: tsNow}));
      sessionStorage.setItem('yt-player-volume', JSON.stringify({data: JSON.stringify({volume: 100, muted: false}), creation: tsNow}));
    } catch (e) {}

    var lastUnmutedUrl = '';
    function tryAutoUnmuteYt(v) {
      if (!v || v.tagName !== 'VIDEO') v = document.querySelector('video');
      if (!v) return;
      var curUrl = location.href || '';
      if (curUrl.indexOf('/watch') === -1 && curUrl.indexOf('/shorts/') === -1 && curUrl.indexOf('/live/') === -1) return;
      if (lastUnmutedUrl === curUrl) return;
      var pl = document.querySelector('.html5-video-player');
      if (pl && pl.classList.contains('ad-showing')) return;
      lastUnmutedUrl = curUrl;
      function doUnmute() {
        var player = document.getElementById('movie_player');
        if (player && player.classList && player.classList.contains('ad-showing')) return;
        var unmuteBtn = document.querySelector('button[aria-label*="Toque para ativar"], button[aria-label*="Tap to unmute"], .ytm-sound-off-button, button.ytp-unmute');
        if (unmuteBtn && unmuteBtn.offsetParent !== null) {
          try { unmuteBtn.click(); } catch (e) {}
        }
        try {
          if (player && player.unMute) player.unMute();
          if (player && player.setVolume) player.setVolume(100);
        } catch (e) {}
        if (v.muted) v.muted = false;
        if (v.volume === 0) v.volume = 1.0;
      }
      doUnmute();
      setTimeout(doUnmute, 250);
      setTimeout(doUnmute, 800);
    }
    document.addEventListener('playing', function(ev) { tryAutoUnmuteYt(ev.target); }, true);
    document.addEventListener('loadeddata', function(ev) { tryAutoUnmuteYt(ev.target); }, true);

    // Bulletproof YouTube player controls auto-hide (prevents hover/pointer loops from keeping controls pinned)
    if (!window.__bananaYtCtrlHide) {
      window.__bananaYtCtrlHide = true;
      var lastCtrlInputTs = Date.now();
      var lastPtrX = -9999, lastPtrY = -9999;
      function wakeYtControls() {
        lastCtrlInputTs = Date.now();
        document.documentElement.classList.remove('banana-yt-hide-controls');
      }
      ['touchstart', 'pointerdown', 'mousedown', 'keydown'].forEach(function(evName) {
        document.addEventListener(evName, wakeYtControls, true);
      });
      function onMoveGuard(ev) {
        var cx = ev.clientX || 0, cy = ev.clientY || 0;
        if (Math.abs(cx - lastPtrX) <= 2 && Math.abs(cy - lastPtrY) <= 2) {
          ev.stopImmediatePropagation();
          return;
        }
        lastPtrX = cx;
        lastPtrY = cy;
        wakeYtControls();
      }
      document.addEventListener('mousemove', onMoveGuard, true);
      document.addEventListener('pointermove', onMoveGuard, true);
      setInterval(function() {
        var v = document.querySelector('video');
        if (!v || v.paused || v.ended) {
          document.documentElement.classList.remove('banana-yt-hide-controls');
          return;
        }
        if (Date.now() - lastCtrlInputTs > 3200) {
          document.documentElement.classList.add('banana-yt-hide-controls');
          var mp = document.getElementById('movie_player') || document.querySelector('.html5-video-player');
          if (mp && mp.classList && !mp.classList.contains('ytp-autohide')) {
            mp.classList.add('ytp-autohide');
          }
        }
      }, 600);
    }
  }

  var wasNativeFs = false;
  function onFsChange() {
    var nativeFs = !!(document.fullscreenElement || document.webkitFullscreenElement);
    if (nativeFs) {
      wasNativeFs = true;
      window.__bananaFsFlag = true;
    } else if (wasNativeFs) {
      wasNativeFs = false;
      window.__bananaFsFlag = false;
    } else if (!document.documentElement.classList.contains('banana-fs-active')) {
      window.__bananaFsFlag = false;
    }
    applyVideoTransform();
    notifyHostFs(isFsNow());
  }
  document.addEventListener('fullscreenchange', onFsChange, true);
  document.addEventListener('webkitfullscreenchange', onFsChange, true);
  window.addEventListener('resize', applyVideoTransform, true);
  document.addEventListener('loadedmetadata', applyVideoTransform, true);
  document.addEventListener('playing', applyVideoTransform, true);
  setInterval(function() {
    if (isFsNow()) {
      var v = document.querySelector('video');
      if (!v || !v.isConnected) {
        window.__bananaExitFs();
        return;
      }
      applyVideoTransform();
    }
  }, 800);

  // Auto Trackpad <-> Keyboard switching on text field focus (for RG DS+ non-touch top screen)
  function isEditableEl(el) {
    if (!el || el.nodeType !== 1) return false;
    if (el.isContentEditable) return true;
    var tag = (el.tagName || '').toUpperCase();
    if (tag === 'TEXTAREA') return !el.readOnly && !el.disabled;
    if (tag === 'INPUT') {
      var t = (el.type || 'text').toLowerCase();
      if (t === 'button' || t === 'submit' || t === 'reset' || t === 'checkbox' ||
          t === 'radio' || t === 'file' || t === 'image' || t === 'range' ||
          t === 'color' || t === 'hidden') return false;
      return !el.readOnly && !el.disabled;
    }
    return false;
  }
  function notifyInputFocus(on) {
    try {
      if (window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.bananaInputFocus) {
        window.webkit.messageHandlers.bananaInputFocus.postMessage(on ? '1' : '0');
      }
    } catch (e) {}
  }
  var blurTimer = 0;
  document.addEventListener('focusin', function(ev) {
    if (blurTimer) { clearTimeout(blurTimer); blurTimer = 0; }
    if (isEditableEl(ev.target)) notifyInputFocus(true);
  }, true);
  document.addEventListener('focusout', function() {
    if (blurTimer) clearTimeout(blurTimer);
    blurTimer = setTimeout(function() {
      blurTimer = 0;
      if (!isEditableEl(document.activeElement)) notifyInputFocus(false);
    }, 180);
  }, true);

  // Dia-Browser-style adaptive site theme color extractor (<0.1ms, runs once on load + SPA title change)
  var lastReportedTheme = '';
  function reportSiteThemeColor() {
    try {
      if (!window.webkit || !window.webkit.messageHandlers || !window.webkit.messageHandlers.bananaThemeColor) return;
      var col = '';
      var metas = document.querySelectorAll('meta[name="theme-color"]');
      for (var i = 0; i < metas.length; i++) {
        var c = (metas[i].getAttribute('content') || '').trim();
        if (c) { col = c; break; }
      }
      if (!col) {
        var probes = [
          document.querySelector('header, nav, [role="banner"], #masthead-container, ytm-mobile-topbar-renderer'),
          document.body,
          document.documentElement
        ];
        for (var p = 0; p < probes.length; p++) {
          if (!probes[p]) continue;
          var bg = (window.getComputedStyle(probes[p]).backgroundColor || '').trim();
          if (bg && bg !== 'transparent' && bg.indexOf('rgba(0, 0, 0, 0)') === -1) {
            col = bg;
            break;
          }
        }
      }
      if (col && col !== lastReportedTheme) {
        lastReportedTheme = col;
        window.webkit.messageHandlers.bananaThemeColor.postMessage(col);
      }
    } catch (e) {}
  }
  if (document.readyState === 'complete') setTimeout(reportSiteThemeColor, 120);
  else window.addEventListener('load', function() { setTimeout(reportSiteThemeColor, 120); }, { once: true });
  window.addEventListener('popstate', function() { setTimeout(reportSiteThemeColor, 250); });
})();
)JS";

std::string BuildYouTubeQualityJs(int maxHeight) {
    if (maxHeight <= 0) return "";
    const char* ytQualStr = (maxHeight <= 360) ? "medium" : "large";
    char buf[4096];
    std::snprintf(buf, sizeof(buf), R"JS(
(function() {
  if (location.hostname.indexOf('youtube.com') === -1 && location.hostname.indexOf('youtu.be') === -1) return;
  if (window.__bananaYtQualInstalled) return;
  window.__bananaYtQualInstalled = true;
  var MAX_H = %d;
  var MAX_FPS = 32;

  try {
    var now = Date.now();
    var exp = now + 86400000 * 30;
    localStorage.setItem('yt-player-quality', JSON.stringify({data: JSON.stringify({quality: MAX_H, previousQuality: MAX_H}), expiration: exp, creation: now}));
    localStorage.setItem('yt-player-av1-pref', JSON.stringify({data: '0', expiration: exp, creation: now}));
  } catch (e) {}

  // Only reject AV1 in MSE (software AV1 stalls Cortex-A55); never reject H.264/VP9 resolutions here so MSE never deadlocks!
  function wrapMse(Ctor) {
    if (!Ctor || !Ctor.isTypeSupported) return;
    var orig = Ctor.isTypeSupported.bind(Ctor);
    Ctor.isTypeSupported = function(mime) {
      if (typeof mime === 'string') {
        var m = mime.toLowerCase();
        if (m.indexOf('video/') !== -1 && (m.indexOf('av01') !== -1 || m.indexOf('av1') !== -1)) {
          return false;
        }
      }
      return orig(mime);
    };
  }
  if (window.MediaSource) wrapMse(window.MediaSource);
  if (window.ManagedMediaSource) wrapMse(window.ManagedMediaSource);

  // Instant zero-stall MediaCapabilities hint: avoids spawning 30+ concurrent GStreamer decoder pipelines on m.youtube.com startup!
  if (navigator.mediaCapabilities && navigator.mediaCapabilities.decodingInfo) {
    var origDecode = navigator.mediaCapabilities.decodingInfo.bind(navigator.mediaCapabilities);
    navigator.mediaCapabilities.decodingInfo = function(cfg) {
      if (cfg && cfg.video) {
        var ct = (cfg.video.contentType || '').toLowerCase();
        if (ct.indexOf('av01') !== -1 || ct.indexOf('av1') !== -1) {
          return Promise.resolve({supported: false, smooth: false, powerEfficient: false});
        }
        var tooTall = !!(cfg.video.height && cfg.video.height > MAX_H);
        var tooFast = !!(cfg.video.framerate && cfg.video.framerate > MAX_FPS);
        var isVp9 = (ct.indexOf('vp9') !== -1 || ct.indexOf('vp09') !== -1);
        if (ct.indexOf('avc1') !== -1 || ct.indexOf('h264') !== -1 || isVp9) {
          var fast = (!tooTall && !tooFast && !isVp9);
          return Promise.resolve({supported: true, smooth: fast, powerEfficient: fast});
        }
      } else if (cfg && cfg.audio && !cfg.video) {
        var act = (cfg.audio.contentType || '').toLowerCase();
        if (act.indexOf('mp4a') !== -1 || act.indexOf('opus') !== -1 || act.indexOf('vorbis') !== -1) {
          return Promise.resolve({supported: true, smooth: true, powerEfficient: true});
        }
      }
      return origDecode(cfg);
    };
  }

  // Gently apply preferred quality range ONCE per video ID (avoids mid-playback stalls)
  var lastVid = '';
  setInterval(function() {
    var p = document.getElementById('movie_player');
    if (!p || !p.setPlaybackQualityRange || !p.getVideoData) return;
    try {
      var vd = p.getVideoData();
      var vid = (vd && vd.video_id) ? vd.video_id : '';
      if (vid && vid !== lastVid) {
        lastVid = vid;
        p.setPlaybackQualityRange('%s', '%s');
      }
    } catch (e) {}
  }, 2500);
})();
)JS", maxHeight, ytQualStr, ytQualStr);
    return buf;
}

// -------------------- ENUMS & LOCALIZATION --------------------
enum class Lang { PtBr = 0, En = 1, Es = 2, Ru = 3, Fr = 4, De = 5 };

inline const char* Tr(Lang l, const char* pt, const char* en, const char* es, const char* ru,
                      const char* fr = nullptr, const char* de = nullptr) {
    switch (l) {
        case Lang::PtBr: return pt;
        case Lang::Es:   return es;
        case Lang::Ru:   return ru;
        case Lang::Fr:   return fr ? fr : en;
        case Lang::De:   return de ? de : en;
        default:         return en;
    }
}

enum class ThemeMode {
    Dark = 0,
    Light = 1
};

enum class BookmarkUaMode : uint8_t {
    Default = 0,
    Mobile = 1,
    Desktop = 2
};

enum class SearchEngine {
    DdgLite = 0,
    DuckDuckGo = 1,
    Google = 2,
    Brave = 3
};

enum class VideoAspect {
    Fit = 0,
    Zoom14_9 = 1,
    Crop = 2,
    Stretch = 3
};

enum class VideoQuality {
    Auto = 0,
    Cap480p = 1,
    Cap360p = 2
};

enum class SettingsSection {
    General = 0,
    Appearance = 1,
    Browsing = 2,
    Privacy = 3,
    Controls = 4,
    Debug = 5,
    About = 6
};

const char* VideoAspectCssKey(VideoAspect a) {
    switch (a) {
        case VideoAspect::Zoom14_9: return "14-9";
        case VideoAspect::Crop:     return "crop";
        case VideoAspect::Stretch:  return "stretch";
        default:                    return "fit";
    }
}

const char* VideoAspectLabel(VideoAspect a, Lang l) {
    switch (a) {
        case VideoAspect::Fit:      return Tr(l, "Original (Fit)", "Original (Fit)", "Original (Ajustar)", "Оригинал", "Original", "Original");
        case VideoAspect::Zoom14_9: return "Zoom 14:9";
        case VideoAspect::Crop:     return Tr(l, "Preencher (Crop)", "Fill (Crop)", "Rellenar (Recorte)", "Заполнить", "Remplir (Recadrer)", "Füllen (Zuschnitt)");
        case VideoAspect::Stretch:  return Tr(l, "Esticar (Stretch)", "Stretch (Fill)", "Estirar (Pantalla)", "Растянуть", "Étirer", "Strecken");
    }
    return "Original";
}

const char* SearchEngineHome(SearchEngine e) {
    switch (e) {
        case SearchEngine::DuckDuckGo: return "https://duckduckgo.com";
        case SearchEngine::Google:     return "https://www.google.com";
        case SearchEngine::Brave:      return "https://search.brave.com";
        default:                       return "https://lite.duckduckgo.com";
    }
}

std::string SearchEngineQueryUrl(SearchEngine e, const std::string& encodedQuery) {
    switch (e) {
        case SearchEngine::DuckDuckGo: return "https://duckduckgo.com/?q=" + encodedQuery;
        case SearchEngine::Google:     return "https://www.google.com/search?q=" + encodedQuery;
        case SearchEngine::Brave:      return "https://search.brave.com/search?q=" + encodedQuery;
        default:                       return "https://lite.duckduckgo.com/lite/?q=" + encodedQuery;
    }
}

struct UiStrings {
    const char* tabKeyboard;
    const char* tabLibrary;
    const char* subBookmarks;
    const char* subHistory;
    const char* subDownloads;
    const char* goBtn;
    const char* sendBtn;
    const char* spaceKey;
    const char* typingPage;
    const char* typingUrl;
    const char* newTab;
    const char* noBookmarks;
    const char* noHistory;
    const char* noDownloads;
    // Settings sidebar
    const char* secGeneral;
    const char* secAppearance;
    const char* secBrowsing;
    const char* secPrivacy;
    const char* secControls;
    const char* secAbout;
    // Settings labels
    const char* languageLbl;
    const char* exitSectionLbl;
    const char* exitBrowserBtn;
    const char* exitHint;
    const char* themeLbl;
    const char* themeDark;
    const char* themeLight;
    const char* accentLbl;
    const char* modeLbl;
    const char* modeMobile;
    const char* modeDesktop;
    const char* searchLbl;
    const char* aspectLbl;
    const char* aspectHint;
    const char* defaultZoomLbl;
    const char* adBlockTitle;
    const char* adBlockDesc;
    const char* clearDataBtn;
    const char* clearedMsg;
    const char* cinemaLbl;
    const char* ytQualLbl;
    const char* ytQualHint;
    const char* ytQualAuto;
    const char* ytQual480;
    const char* ytQual360;
    const char* liteModeTitle;
    const char* liteModeDesc;
    const char* imgOptTitle;
    const char* imgOptDesc;
    const char* exitFsBtn;
    const char* enterFsBtn;
    const char* profileTitle;
    const char* profileNoName;
    const char* editNameBtn;
    const char* saveNameBtn;
    const char* editingNameBadge;
    const char* startPageTitle;
    const char* startPageDesc;
    const char* searchPlaceholder;
    const char* avatarGoogle;
    const char* avatarLocal;
    const char* avatarHint;
    const char* autoOffLbl;
    const char* autoOffNever;
    const char* dtapWakeTitle;
    const char* dtapWakeDesc;
};

const UiStrings kStrPt = {
    "Teclado",
    "Biblioteca",
    "★ Favoritos",
    "Histórico",
    "Downloads",
    "IR",
    "Enviar",
    "Espaço",
    "Página",
    "URL",
    "Nova Aba",
    "Nenhum favorito salvo. Toque em ★ para salvar a página atual.",
    "Nenhum site visitado ainda.",
    "Nenhum download ainda. Arquivos salvos em /data/Downloads/.",
    "Geral",
    "Aparência",
    "Navegação",
    "Privacidade",
    "Controles",
    "Sobre",
    "Idioma",
    "Encerrar",
    "Sair do BananaBrowser",
    "Salva suas abas e volta para o menu do BananaOS.",
    "Tema",
    "Escuro",
    "Claro",
    "Cor de destaque",
    "Modo de navegação",
    "Mobile (Celular)",
    "Desktop (PC)",
    "Buscador padrão",
    "Proporção de vídeo (Tela Cheia)",
    "Dica: aperte R2 no vídeo para alternar na hora.",
    "Zoom padrão das páginas",
    "Bloqueador de anúncios (AdBlock)",
    "Bloqueia rastreadores, banners e anúncios do YouTube.",
    "Limpar cache e cookies",
    "Dados limpos!",
    "Apagar Tela",
    "Qualidade máx. YouTube (H.264 30fps)",
    "Reduz muito o uso da CPU na tela 640x480.",
    "Automático",
    "480p (Ideal)",
    "360p (Ultra leve)",
    "Modo Leve (Discord / sites pesados)",
    "Desativa blur e sombras CSS pesadas.",
    "Otimizar imagens 4K (≤ 400px)",
    "Reduz imagens gigantes sem alterar o layout dos sites.",
    "Sair FS",
    "Tela Cheia",
    "Perfil",
    "Sem nome definido",
    "Editar nome",
    "Salvar",
    "Editando nome",
    "Página inicial personalizada",
    "Mostra saudação, busca rápida e cards de favoritos em novas abas.",
    "Pesquisar",
    "Foto sincronizada do Google",
    "Foto local (userdata/avatar)",
    "Faça login no Google/YouTube para puxar sua foto",
    "Apagar tela de baixo por inatividade",
    "Nunca",
    "Toque duplo para acender tela",
    "Exige 2 toques rápidos para ligar a tela de baixo apagada."
};

const UiStrings kStrEn = {
    "Keyboard",
    "Library",
    "★ Bookmarks",
    "History",
    "Downloads",
    "GO",
    "Send",
    "Space",
    "Page",
    "URL",
    "New Tab",
    "No bookmarks yet. Tap ★ to save the current page.",
    "No recent history yet.",
    "No downloads yet. Files are saved to /data/Downloads/.",
    "General",
    "Appearance",
    "Browsing",
    "Privacy",
    "Controls",
    "About",
    "Language",
    "Exit",
    "Exit BananaBrowser",
    "Saves your open tabs and returns to BananaOS.",
    "Theme",
    "Dark",
    "Light",
    "Accent color",
    "Browsing mode",
    "Mobile",
    "Desktop",
    "Default search engine",
    "Video aspect ratio (Fullscreen)",
    "Tip: press R2 during fullscreen video to cycle live.",
    "Default page zoom",
    "Ad blocker (AdBlock)",
    "Blocks trackers, banners, and YouTube ads natively.",
    "Clear cache & cookies",
    "Data cleared!",
    "Screen Off",
    "YouTube Max Quality (H.264 30fps)",
    "Cuts CPU load dramatically on 640x480 screen.",
    "Auto",
    "480p (Best)",
    "360p (Fastest)",
    "Lite Mode (Discord / heavy sites)",
    "Disables heavy CSS blur and shadows.",
    "Optimize 4K Images (≤ 400px)",
    "Downscales huge images without breaking site layout.",
    "Exit FS",
    "Fullscreen",
    "Profile",
    "No nickname set",
    "Edit name",
    "Save",
    "Editing name",
    "Custom Start Page",
    "Shows greeting, search bar, and bookmark cards on new tabs.",
    "Search",
    "Synced from Google account",
    "Local photo (userdata/avatar)",
    "Sign in to Google/YouTube to sync your avatar",
    "Auto-turn off bottom screen",
    "Never",
    "Double-tap to wake screen",
    "Require 2 quick taps to turn the bottom screen back on."
};

const UiStrings kStrEs = {
    "Teclado",
    "Biblioteca",
    "★ Favoritos",
    "Historial",
    "Descargas",
    "IR",
    "Enviar",
    "Espacio",
    "Página",
    "URL",
    "Nueva Pestaña",
    "Sin favoritos aún. Toca ★ para guardar la página actual.",
    "Aún no hay historial reciente.",
    "Sin descargas aún. Archivos en /data/Downloads/.",
    "General",
    "Apariencia",
    "Navegación",
    "Privacidad",
    "Controles",
    "Acerca de",
    "Idioma",
    "Salir",
    "Salir de BananaBrowser",
    "Guarda tus pestañas abiertas y vuelve a BananaOS.",
    "Tema",
    "Oscuro",
    "Claro",
    "Color de acento",
    "Modo de navegación",
    "Móvil",
    "Escritorio (PC)",
    "Buscador predeterminado",
    "Proporción de video (Pantalla completa)",
    "Consejo: pulsa R2 en pantalla completa para cambiar.",
    "Zoom predeterminado",
    "Bloqueador de anuncios (AdBlock)",
    "Bloquea rastreadores, banners y anuncios de YouTube.",
    "Borrar caché y cookies",
    "¡Datos borrados!",
    "Apagar pantalla",
    "Calidad máx. YouTube (H.264 30fps)",
    "Reduce mucho el uso de CPU en pantalla 640x480.",
    "Automático",
    "480p (Ideal)",
    "360p (Rápido)",
    "Modo Ligero (Discord / sitios pesados)",
    "Desactiva desenfoques y sombras CSS pesadas.",
    "Optimizar imágenes 4K (≤ 400px)",
    "Reduce imágenes enormes sin romper el diseño.",
    "Salir PC",
    "Pant. Comp.",
    "Perfil",
    "Sin nombre definido",
    "Editar nombre",
    "Guardar",
    "Editando nombre",
    "Página de inicio personalizada",
    "Muestra saludo, búsqueda rápida y tarjetas de favoritos.",
    "Buscar",
    "Foto sincronizada de Google",
    "Foto local (userdata/avatar)",
    "Inicia sesión en Google/YouTube para sincronizar tu foto",
    "Apagar pantalla inferior por inactividad",
    "Nunca",
    "Doble toque para encender pantalla",
    "Requiere 2 toques rápidos para encender la pantalla inferior."
};

const UiStrings kStrRu = {
    "Клавиатура",
    "Библиотека",
    "★ Закладки",
    "История",
    "Загрузки",
    "ОК",
    "Отпр.",
    "Пробел",
    "Стран.",
    "URL",
    "Новая вкладка",
    "Закладок пока нет. Нажмите ★, чтобы сохранить страницу.",
    "История просмотров пуста.",
    "Загрузок пока нет. Файлы сохраняются в /data/Downloads/.",
    "Общие",
    "Внешний вид",
    "Браузер",
    "Приватность",
    "Управление",
    "О программе",
    "Язык",
    "Выход",
    "Выйти из BananaBrowser",
    "Сохраняет открытые вкладки и возвращает в BananaOS.",
    "Тема",
    "Тёмная",
    "Светлая",
    "Цвет акцента",
    "Режим просмотра",
    "Мобильный",
    "ПК (Десктоп)",
    "Поисковая система",
    "Формат видео (Полный экран)",
    "Совет: нажмите R2 в полном экране для смены формата.",
    "Масштаб страниц",
    "Блокировщик рекламы (AdBlock)",
    "Блокирует трекеры, баннеры и рекламу YouTube.",
    "Очистить кэш и куки",
    "Очищено!",
    "Экран выкл.",
    "Макс. качество YouTube (H.264 30fps)",
    "Сильно снижает нагрузку на ЦП при 640x480.",
    "Авто",
    "480p (Оптим.)",
    "360p (Быстро)",
    "Лёгкий режим (Discord / тяжёлые сайты)",
    "Отключает тяжёлое размытие и CSS-тени.",
    "Сжимать 4K-изображения (≤ 400px)",
    "Уменьшает огромные картинки без поломки вёрстки.",
    "Выйти ПЭ",
    "Полн. экран",
    "Профиль",
    "Имя не задано",
    "Изменить имя",
    "Сохр.",
    "Ввод имени",
    "Домашняя страница",
    "Приветствие, быстрый поиск и карточки закладок.",
    "Поиск",
    "Фото из аккаунта Google",
    "Локальное фото (userdata/avatar)",
    "Войдите в Google/YouTube для синхронизации аватара",
    "Автовыкл. нижнего экрана",
    "Никогда",
    "Двойное касание для включения",
    "Требовать 2 быстрых касания для включения экрана."
};

const UiStrings kStrFr = {
    "Clavier",
    "Bibliothèque",
    "★ Favoris",
    "Historique",
    "Télécharg.",
    "OK",
    "Envoyer",
    "Espace",
    "Page",
    "URL",
    "Nouvel onglet",
    "Aucun favori. Touchez ★ pour enregistrer la page.",
    "Aucun historique récent.",
    "Aucun téléchargement. Fichiers dans /data/Downloads/.",
    "Général",
    "Apparence",
    "Navigation",
    "Confidentialité",
    "Contrôles",
    "À propos",
    "Langue",
    "Quitter",
    "Quitter BananaBrowser",
    "Enregistre vos onglets et revient à BananaOS.",
    "Thème",
    "Sombre",
    "Clair",
    "Couleur d'accent",
    "Mode de navigation",
    "Mobile",
    "Bureau (PC)",
    "Moteur de recherche",
    "Format vidéo (Plein écran)",
    "Astuce : appuyez sur R2 en plein écran pour changer.",
    "Zoom par défaut",
    "Bloqueur de pubs (AdBlock)",
    "Bloque les traqueurs, bannières et pubs YouTube.",
    "Vider le cache et les cookies",
    "Données effacées !",
    "Écran éteint",
    "Qualité max. YouTube (H.264 30fps)",
    "Réduit fortement la charge CPU en 640x480.",
    "Auto",
    "480p (Idéal)",
    "360p (Rapide)",
    "Mode Léger (Discord / sites lourds)",
    "Désactive le flou et les ombres CSS lourdes.",
    "Optimiser les images 4K (≤ 400px)",
    "Réduit les grandes images sans casser la mise en page.",
    "Quitter PE",
    "Plein écran",
    "Profil",
    "Aucun pseudo défini",
    "Modifier",
    "Enreg.",
    "Édition du nom",
    "Page d'accueil personnalisée",
    "Affiche un accueil, une recherche rapide et vos favoris.",
    "Rechercher",
    "Photo synchronisée Google",
    "Photo locale (userdata/avatar)",
    "Connectez-vous à Google/YouTube pour votre avatar",
    "Éteindre l'écran inférieur",
    "Jamais",
    "Double appui pour réveiller",
    "Exige 2 touches rapides pour rallumer l'écran inférieur."
};

const UiStrings kStrDe = {
    "Tastatur",
    "Bibliothek",
    "★ Favoriten",
    "Verlauf",
    "Downloads",
    "LOS",
    "Senden",
    "Leertaste",
    "Seite",
    "URL",
    "Neuer Tab",
    "Keine Favoriten. Tippe auf ★, um die Seite zu speichern.",
    "Noch kein Verlauf vorhanden.",
    "Keine Downloads. Gespeichert unter /data/Downloads/.",
    "Allgemein",
    "Darstellung",
    "Browser",
    "Datenschutz",
    "Steuerung",
    "Über",
    "Sprache",
    "Beenden",
    "BananaBrowser beenden",
    "Speichert offene Tabs und kehrt zu BananaOS zurück.",
    "Design",
    "Dunkel",
    "Hell",
    "Akzentfarbe",
    "Browser-Modus",
    "Mobil",
    "Desktop (PC)",
    "Standardsuchmaschine",
    "Videoformat (Vollbild)",
    "Tipp: R2 im Vollbild drücken zum Umschalten.",
    "Standard-Seiten-Zoom",
    "Werbeblocker (AdBlock)",
    "Blockiert Tracker, Banner und YouTube-Werbung.",
    "Cache & Cookies löschen",
    "Daten gelöscht!",
    "Bildschirm aus",
    "Max. YouTube-Qualität (H.264 30fps)",
    "Senkt die CPU-Last bei 640x480 deutlich.",
    "Auto",
    "480p (Optimal)",
    "360p (Schnell)",
    "Lite-Modus (Discord / schwere Seiten)",
    "Deaktiviert aufwendige CSS-Unschärfe und Schatten.",
    "4K-Bilder optimieren (≤ 400px)",
    "Verkleinert riesige Bilder ohne Layout-Fehler.",
    "Vollb. aus",
    "Vollbild",
    "Profil",
    "Kein Name festgelegt",
    "Name ändern",
    "Speich.",
    "Name bearbeiten",
    "Eigene Startseite",
    "Zeigt Begrüßung, Schnellsuche und Favoriten-Karten.",
    "Suchen",
    "Mit Google synchronisiert",
    "Lokales Foto (userdata/avatar)",
    "Bei Google/YouTube anmelden für Avatar-Sync",
    "Unteren Bildschirm ausschalten",
    "Nie",
    "Doppeltippen zum Aufwecken",
    "Erfordert 2 schnelles Tippen zum Einschalten."
};

const UiStrings& S(Lang l) {
    switch (l) {
        case Lang::PtBr: return kStrPt;
        case Lang::Es:   return kStrEs;
        case Lang::Ru:   return kStrRu;
        case Lang::Fr:   return kStrFr;
        case Lang::De:   return kStrDe;
        default:         return kStrEn;
    }
}

struct AccentOption {
    const char* namePt;
    const char* nameEn;
    const char* nameEs;
    const char* nameRu;
    const char* nameFr;
    const char* nameDe;
    ImVec4 color;
    ImVec4 colorSoft; // secondary gradient color for Zen-style active highlight
    ImVec4 textOnAccent;
};

const AccentOption kAccents[] = {
    {"Banana",   "Banana", "Banana",   "Банан",      "Banane",  "Banane",  ImVec4(0.941f, 0.706f, 0.161f, 1.0f), ImVec4(1.00f, 0.81f, 0.36f, 1.0f), ImVec4(0.09f, 0.09f, 0.11f, 1.0f)},
    {"Verde",    "Green",  "Verde",    "Зелёный",    "Vert",    "Grün",    ImVec4(0.180f, 0.482f, 0.212f, 1.0f), ImVec4(0.32f, 0.66f, 0.35f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Azul",     "Blue",   "Azul",     "Синий",      "Bleu",    "Blau",    ImVec4(0.290f, 0.624f, 0.878f, 1.0f), ImVec4(0.49f, 0.75f, 0.95f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Ciano",    "Cyan",   "Cian",     "Голубой",    "Cyan",    "Cyan",    ImVec4(0.078f, 0.588f, 0.659f, 1.0f), ImVec4(0.20f, 0.72f, 0.78f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Roxo",     "Purple", "Morado",   "Фиолетовый", "Violet",  "Lila",    ImVec4(0.545f, 0.384f, 0.851f, 1.0f), ImVec4(0.70f, 0.56f, 0.94f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Rosa",     "Pink",   "Rosa",     "Розовый",    "Rose",    "Rosa",    ImVec4(0.875f, 0.353f, 0.584f, 1.0f), ImVec4(0.95f, 0.54f, 0.72f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Laranja",  "Orange", "Naranja",  "Оранжевый",  "Orange",  "Orange",  ImVec4(0.910f, 0.424f, 0.122f, 1.0f), ImVec4(0.97f, 0.58f, 0.28f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Vermelho", "Red",    "Rojo",     "Красный",    "Rouge",   "Rot",     ImVec4(0.863f, 0.259f, 0.282f, 1.0f), ImVec4(0.95f, 0.46f, 0.46f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)}
};
constexpr int kAccentCount = static_cast<int>(sizeof(kAccents) / sizeof(kAccents[0]));

inline const char* AccentLabel(int idx, Lang l) {
    const auto& a = kAccents[std::clamp(idx, 0, kAccentCount - 1)];
    return Tr(l, a.namePt, a.nameEn, a.nameEs, a.nameRu, a.nameFr, a.nameDe);
}

// -------------------- SYSTEM HELPERS --------------------
size_t GetTotalRamMb() {
    std::ifstream f("/proc/meminfo");
    std::string key;
    size_t kb = 0;
    while (f >> key >> kb) {
        if (key == "MemTotal:") return kb / 1024;
        std::string rest;
        std::getline(f, rest);
    }
    return 3072;
}

size_t GetMemAvailableMb() {
    std::ifstream f("/proc/meminfo");
    std::string key;
    size_t kb = 0;
    while (f >> key >> kb) {
        if (key == "MemAvailable:") return kb / 1024;
        std::string rest;
        std::getline(f, rest);
    }
    return 1024;
}

size_t ReadProcVmRssKb(const std::string& statusPath) {
    std::ifstream sf(statusPath);
    std::string k;
    size_t kb = 0;
    while (sf >> k) {
        if (k == "VmRSS:") {
            sf >> kb;
            return kb;
        }
        std::string rest;
        std::getline(sf, rest);
    }
    return 0;
}

static size_t GetWpeWebProcessRssMb() {
    size_t webKb = 0;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator("/proc", fs::directory_options::skip_permission_denied, ec)) {
        std::string pidStr = entry.path().filename().string();
        if (pidStr.empty() || !std::isdigit(static_cast<unsigned char>(pidStr[0]))) continue;
        std::ifstream cf(entry.path() / "comm");
        std::string comm;
        if (!(cf >> comm)) continue;
        if (comm.find("WPEWebProcess") == std::string::npos) continue;

        bool gotPss = false;
        std::ifstream pf(entry.path() / "smaps_rollup");
        std::string line;
        while (std::getline(pf, line)) {
            if (line.rfind("Pss:", 0) == 0) {
                uint64_t kb = 0;
                if (std::sscanf(line.c_str() + 4, "%llu", reinterpret_cast<unsigned long long*>(&kb)) == 1) {
                    webKb += kb;
                    gotPss = true;
                }
                break;
            }
        }
        if (!gotPss) {
            webKb += ReadProcVmRssKb((entry.path() / "status").string());
        }
    }
    return webKb / 1024;
}

void LogMemoryTelemetry(const char* eventTag, const std::string& extra = "") {
    size_t memAvailKb = 0;
    {
        std::ifstream f("/proc/meminfo");
        std::string k;
        size_t kb = 0;
        while (f >> k >> kb) {
            if (k == "MemAvailable:") { memAvailKb = kb; break; }
            std::string rest;
            std::getline(f, rest);
        }
    }
    size_t uiRssKb = ReadProcVmRssKb("/proc/self/status");
    size_t webRssKb = 0;
    size_t netRssKb = 0;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator("/proc", fs::directory_options::skip_permission_denied, ec)) {
        std::string pidStr = entry.path().filename().string();
        if (pidStr.empty() || !std::isdigit(static_cast<unsigned char>(pidStr[0]))) continue;
        std::ifstream cf(entry.path() / "comm");
        std::string comm;
        if (!(cf >> comm)) continue;
        if (comm.find("WPEWebProcess") != std::string::npos) {
            webRssKb += ReadProcVmRssKb((entry.path() / "status").string());
        } else if (comm.find("WPENetwork") != std::string::npos) {
            netRssKb += ReadProcVmRssKb((entry.path() / "status").string());
        }
    }
    std::fprintf(stderr,
                 "[mem-log] %s | MemAvailable=%zuMB | VmRSS: UI=%zuMB WPEWeb=%zuMB WPENet=%zuMB%s%s\n",
                 eventTag ? eventTag : "state",
                 memAvailKb / 1024,
                 uiRssKb / 1024,
                 webRssKb / 1024,
                 netRssKb / 1024,
                 extra.empty() ? "" : " | ",
                 extra.c_str());
    std::fflush(stderr);
    std::fflush(stdout);
}

void SetUiBacklightPower(bool on, bool swapped) {
    // On RG DS DTB: backlight0 is physical bottom screen (DSI-1), backlight1 is physical top screen (DSI-2)
    const char* uiBl  = swapped ? "/sys/class/backlight/backlight1/bl_power"
                                : "/sys/class/backlight/backlight0/bl_power";
    const char* webBl = swapped ? "/sys/class/backlight/backlight0/bl_power"
                                : "/sys/class/backlight/backlight1/bl_power";
    { std::ofstream f(webBl); if (f) f << "0\n"; }
    { std::ofstream f(uiBl);  if (f) f << (on ? "0\n" : "4\n"); }
}

void RestoreAllBacklights() {
    { std::ofstream f("/sys/class/backlight/backlight0/bl_power"); if (f) f << "0\n"; }
    { std::ofstream f("/sys/class/backlight/backlight1/bl_power"); if (f) f << "0\n"; }
}

enum class PowerMode { Auto = 0, MaxPerf = 1, Eco = 2 };

// Smart dynamic CPU + GPU boost controller (keeps RK3566 cool on idle pages, instant max clock on touch/scroll/load/video!)
struct CpuBoostController {
    std::string govPath;
    std::string savedGov;
    std::string idleCpuGov = "schedutil";
    std::string gpuGovPath;
    std::string savedGpuGov;
    std::string idleGpuGov = "simple_ondemand";
    PowerMode mode = PowerMode::Auto;
    bool active = false;
    bool initializedIdle = false;
    bool wasLoading = false;
    uint32_t loadStartedMs = 0;
    uint32_t boostUntilMs = 0;

    static bool fileHasToken(const std::string& path, const char* tok) {
        std::ifstream f(path);
        std::string w;
        while (f >> w) {
            if (w == tok) return true;
        }
        return false;
    }

    void init() {
        static const char* kPaths[] = {
            "/sys/devices/system/cpu/cpufreq/policy0/scaling_governor",
            "/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"
        };
        for (const char* p : kPaths) {
            std::ifstream in(p);
            std::string g;
            if (in >> g && !g.empty()) {
                govPath = p;
                savedGov = g;
                std::string avail = (fs::path(p).parent_path() / "scaling_available_governors").string();
                if (fileHasToken(avail, "schedutil")) idleCpuGov = "schedutil";
                else if (fileHasToken(avail, "ondemand")) idleCpuGov = "ondemand";
                else idleCpuGov = g;
                break;
            }
        }
        std::error_code ec;
        if (fs::exists("/sys/class/devfreq", ec)) {
            for (const auto& entry : fs::directory_iterator("/sys/class/devfreq", ec)) {
                std::string name = entry.path().filename().string();
                if (name.find("gpu") != std::string::npos) {
                    std::string gp = (entry.path() / "governor").string();
                    std::ifstream gin(gp);
                    std::string gg;
                    if (gin >> gg && !gg.empty()) {
                        gpuGovPath = gp;
                        savedGpuGov = gg;
                        std::string avail = (entry.path() / "available_governors").string();
                        if (fileHasToken(avail, "simple_ondemand")) idleGpuGov = "simple_ondemand";
                        else idleGpuGov = gg;
                        break;
                    }
                }
            }
        }
        std::fprintf(stderr, "[power] CPU gov='%s' (idle='%s') | GPU gov='%s' (idle='%s')\n",
                     savedGov.c_str(), idleCpuGov.c_str(), savedGpuGov.c_str(), idleGpuGov.c_str());
    }

    void writeCpuGov(const std::string& gov) {
        if (govPath.empty() || gov.empty()) return;
        std::ofstream out(govPath);
        if (out) out << gov << "\n";
    }

    void writeGpuGov(const std::string& gov) {
        if (gpuGovPath.empty() || gov.empty()) return;
        std::ofstream out(gpuGovPath);
        if (out) out << gov << "\n";
    }

    void setPerfState(bool high) {
        if (mode == PowerMode::MaxPerf) high = true;
        else if (mode == PowerMode::Eco) high = false;
        if (initializedIdle && active == high) return;
        initializedIdle = true;
        active = high;
        writeCpuGov(high ? "performance" : idleCpuGov);
        writeGpuGov(high ? "performance" : idleGpuGov);
    }

    void applyMode(PowerMode m, uint32_t nowMs) {
        mode = m;
        initializedIdle = false;
        if (m == PowerMode::MaxPerf) setPerfState(true);
        else if (m == PowerMode::Eco) setPerfState(false);
        else setPerfState(nowMs < boostUntilMs);
    }

    void touchBoost(uint32_t nowMs, uint32_t durMs = 1800) {
        if (mode != PowerMode::Auto) return;
        boostUntilMs = std::max(boostUntilMs, nowMs + durMs);
        setPerfState(true);
    }

    void update(bool isLoading, uint32_t nowMs) {
        if (mode == PowerMode::MaxPerf) { setPerfState(true); return; }
        if (mode == PowerMode::Eco)     { setPerfState(false); return; }
        if (!initializedIdle) setPerfState(true);
        if (isLoading && !wasLoading) {
            loadStartedMs = nowMs;
        }
        wasLoading = isLoading;

        if (isLoading && (nowMs - loadStartedMs < 10000)) {
            boostUntilMs = std::max(boostUntilMs, nowMs + 1200);
            setPerfState(true);
        } else if (nowMs >= boostUntilMs) {
            setPerfState(false);
        }
    }

    void restore() {
        if (!savedGov.empty()) writeCpuGov(savedGov);
        if (!savedGpuGov.empty()) writeGpuGov(savedGpuGov);
        active = false;
    }
};

struct BatteryStatus {
    int percent = -1;
    bool charging = false;
};

static int ReadBrowserRssMb() {
    uint64_t totalKb = 0;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator("/proc", fs::directory_options::skip_permission_denied, ec)) {
        std::string pidStr = entry.path().filename().string();
        if (pidStr.empty() || !std::isdigit(static_cast<unsigned char>(pidStr[0]))) continue;
        std::ifstream cf(entry.path() / "comm");
        std::string comm;
        if (!std::getline(cf, comm)) continue;
        if (comm.rfind("BananaBrowser", 0) != 0 && comm.rfind("WPE", 0) != 0) continue;

        // Prefer Pss (Proportional Set Size) from smaps_rollup so shared libs (.so) are not counted 4x!
        bool gotPss = false;
        {
            std::ifstream pf(entry.path() / "smaps_rollup");
            std::string line;
            while (std::getline(pf, line)) {
                if (line.rfind("Pss:", 0) == 0) {
                    uint64_t kb = 0;
                    if (std::sscanf(line.c_str() + 4, "%llu", reinterpret_cast<unsigned long long*>(&kb)) == 1) {
                        totalKb += kb;
                        gotPss = true;
                    }
                    break;
                }
            }
        }
        if (!gotPss) {
            std::ifstream sf(entry.path() / "status");
            std::string line;
            while (std::getline(sf, line)) {
                if (line.rfind("VmRSS:", 0) == 0) {
                    uint64_t kb = 0;
                    if (std::sscanf(line.c_str() + 6, "%llu", reinterpret_cast<unsigned long long*>(&kb)) == 1) {
                        totalKb += kb;
                    }
                    break;
                }
            }
        }
    }
    return static_cast<int>(totalKb / 1024ULL);
}

struct PerfStats {
    int cpuPct = 0;
    int gpuPct = -1;
    int gpuMhz = -1;
    int ramUsedMb = 0;
    int browserRamMb = 0;
    int ramPct = 0;
    int sdPct = 0;
    uint64_t prevCpuTotal = 0;
    uint64_t prevCpuIdle = 0;
    uint64_t prevCpuIowait = 0;
    uint64_t prevMmcIoMs = 0;
    uint32_t prevSampleMs = 0;
    uint32_t lastRssPollMs = 0;
    std::string gpuLoadPath;
    std::string gpuCurFreqPath;
    std::string gpuMaxFreqPath;
    bool pathsScanned = false;

    void scanPaths() {
        if (pathsScanned) return;
        pathsScanned = true;
        std::error_code ec;
        if (!fs::exists("/sys/class/devfreq", ec)) return;
        for (const auto& entry : fs::directory_iterator("/sys/class/devfreq", ec)) {
            std::string name = entry.path().filename().string();
            if (name.find("gpu") == std::string::npos && name.find("mali") == std::string::npos && name.find("fde60000") == std::string::npos) {
                continue;
            }
            std::string base = entry.path().string();
            for (const char* lf : {"/load", "/utilisation", "/gpu_busy_percentage"}) {
                if (fs::exists(base + lf, ec)) {
                    gpuLoadPath = base + lf;
                    break;
                }
            }
            if (fs::exists(base + "/cur_freq", ec) && fs::exists(base + "/max_freq", ec)) {
                gpuCurFreqPath = base + "/cur_freq";
                gpuMaxFreqPath = base + "/max_freq";
            }
            break;
        }
    }

    void poll(uint32_t nowMs, bool pollBrowserRss = false) {
        scanPaths();
        uint32_t dtMs = (prevSampleMs > 0 && nowMs > prevSampleMs) ? (nowMs - prevSampleMs) : 1000u;
        prevSampleMs = nowMs;

        // 1. CPU % + iowait % from /proc/stat
        int iowaitPct = 0;
        {
            std::ifstream f("/proc/stat");
            std::string tag;
            uint64_t user = 0, nice = 0, sys = 0, idle = 0, iowait = 0, irq = 0, softirq = 0, steal = 0;
            if (f >> tag >> user >> nice >> sys >> idle >> iowait >> irq >> softirq >> steal && tag == "cpu") {
                uint64_t total = user + nice + sys + idle + iowait + irq + softirq + steal;
                if (prevCpuTotal > 0 && total > prevCpuTotal) {
                    uint64_t dTotal = total - prevCpuTotal;
                    uint64_t dIdle = (idle >= prevCpuIdle) ? (idle - prevCpuIdle) : 0;
                    uint64_t dIo = (iowait >= prevCpuIowait) ? (iowait - prevCpuIowait) : 0;
                    uint64_t dBusy = (dTotal > dIdle + dIo) ? (dTotal - dIdle - dIo) : 0;
                    cpuPct = std::clamp(static_cast<int>((dBusy * 100ULL) / dTotal), 0, 100);
                    iowaitPct = std::clamp(static_cast<int>((dIo * 100ULL) / dTotal), 0, 100);
                }
                prevCpuTotal = total;
                prevCpuIdle = idle;
                prevCpuIowait = iowait;
            }
        }

        // 2. SD card busy % from /proc/diskstats (mmcblk*) combined with CPU iowait
        int mmcPct = 0;
        {
            std::ifstream f("/proc/diskstats");
            std::string line;
            uint64_t totalIoMs = 0;
            while (std::getline(f, line)) {
                char devName[64] = "";
                unsigned long long r1, r2, r3, r4, w1, w2, w3, w4, inflight, ioMs;
                int major = 0, minor = 0;
                if (std::sscanf(line.c_str(), "%d %d %63s %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
                                &major, &minor, devName, &r1, &r2, &r3, &r4, &w1, &w2, &w3, &w4, &inflight, &ioMs) == 13) {
                    std::string dn(devName);
                    // Whole SD/MMC block devices (mmcblk0, mmcblk1 — skip partitions p1/p2 to avoid double counting)
                    if (dn.rfind("mmcblk", 0) == 0 && dn.find('p') == std::string::npos && dn.find("boot") == std::string::npos) {
                        totalIoMs += ioMs;
                    }
                }
            }
            if (prevMmcIoMs > 0 && totalIoMs >= prevMmcIoMs && dtMs > 0) {
                mmcPct = std::clamp(static_cast<int>(((totalIoMs - prevMmcIoMs) * 100ULL) / dtMs), 0, 100);
            }
            prevMmcIoMs = totalIoMs;
        }
        sdPct = std::max(iowaitPct, mmcPct);

        // 3. Mali-G52 GPU load % (if exposed by kernel) or frequency % / MHz from devfreq
        gpuPct = -1;
        gpuMhz = -1;
        if (!gpuLoadPath.empty()) {
            std::ifstream f(gpuLoadPath);
            int val = -1;
            if (f >> val && val >= 0 && val <= 100) {
                gpuPct = val;
            }
        }
        if (!gpuCurFreqPath.empty()) {
            std::ifstream cf(gpuCurFreqPath);
            uint64_t curF = 0;
            if ((cf >> curF) && curF > 0) {
                gpuMhz = static_cast<int>(curF / 1000000ULL);
                if (gpuPct < 0 && !gpuMaxFreqPath.empty()) {
                    std::ifstream mf(gpuMaxFreqPath);
                    uint64_t maxF = 0;
                    if ((mf >> maxF) && maxF > 0) {
                        gpuPct = std::clamp(static_cast<int>((curF * 100ULL) / maxF), 0, 100);
                    }
                }
            }
        }

        // 4. Total system RAM used (MB & % from /proc/meminfo: browser + system + everything)
        {
            if (pollBrowserRss && (browserRamMb == 0 || lastRssPollMs == 0 || (nowMs - lastRssPollMs >= 3000))) {
                lastRssPollMs = nowMs;
                browserRamMb = ReadBrowserRssMb();
            }
            std::ifstream f("/proc/meminfo");
            std::string k;
            uint64_t v = 0;
            std::string unit;
            uint64_t memTotalKb = 0, memAvailKb = 0;
            while (f >> k >> v >> unit) {
                if (k == "MemTotal:") memTotalKb = v;
                else if (k == "MemAvailable:") memAvailKb = v;
                if (memTotalKb > 0 && memAvailKb > 0) break;
            }
            if (memTotalKb > 0 && memTotalKb >= memAvailKb) {
                uint64_t usedKb = memTotalKb - memAvailKb;
                ramUsedMb = static_cast<int>(usedKb / 1024ULL);
                ramPct = std::clamp(static_cast<int>((usedKb * 100ULL) / memTotalKb), 0, 100);
            }
        }
    }
};

BatteryStatus ReadBatteryStatus() {
    static const char* kDirs[] = {
        "/sys/class/power_supply/battery",
        "/sys/class/power_supply/BAT0",
        "/sys/class/power_supply/rk817-battery"
    };
    BatteryStatus bs;
    for (const char* dir : kDirs) {
        std::ifstream f(std::string(dir) + "/capacity");
        int val = -1;
        if (f >> val && val >= 0 && val <= 100) {
            bs.percent = val;
            std::ifstream sf(std::string(dir) + "/status");
            std::string st;
            if (sf >> st) {
                bs.charging = (st == "Charging" || st == "Full");
            }
            return bs;
        }
    }
    return bs;
}

// Dynamic ALSA mixer volume monitor (via libasound.so.2 dlopen — zero extra link deps, detects RG DS Vol+/Vol- changes!)
struct AlsaVolumeMonitor {
    void* handle = nullptr;
    void* mixer = nullptr;
    void* elem = nullptr;
    long minVol = 0;
    long maxVol = 100;
    int lastPct = -1;
    bool lastMuted = false;
    bool initialized = false;

    using FnOpen = int (*)(void**, int);
    using FnAttach = int (*)(void*, const char*);
    using FnReg = int (*)(void*, void*, void**);
    using FnLoad = int (*)(void*);
    using FnClose = int (*)(void*);
    using FnHandleEvents = int (*)(void*);
    using FnFirstElem = void* (*)(void*);
    using FnNextElem = void* (*)(void*);
    using FnGetName = const char* (*)(void*);
    using FnHasVol = int (*)(void*);
    using FnGetRange = int (*)(void*, long*, long*);
    using FnGetVol = int (*)(void*, int, long*);
    using FnGetDbRange = int (*)(void*, long*, long*);
    using FnGetDb = int (*)(void*, int, long*);
    using FnHasSw = int (*)(void*);
    using FnGetSw = int (*)(void*, int, int*);

    FnClose fnClose = nullptr;
    FnHandleEvents fnHandleEvents = nullptr;
    FnGetVol fnGetVol = nullptr;
    FnGetDbRange fnGetDbRange = nullptr;
    FnGetDb fnGetDb = nullptr;
    FnHasSw fnHasSw = nullptr;
    FnGetSw fnGetSw = nullptr;
    bool hasDbRange = false;
    long minDb = 0;
    long maxDb = 0;

    void init() {
        if (initialized) return;
        initialized = true;
        handle = dlopen("libasound.so.2", RTLD_LAZY);
        if (!handle) return;
        auto fnOpen = reinterpret_cast<FnOpen>(dlsym(handle, "snd_mixer_open"));
        auto fnAttach = reinterpret_cast<FnAttach>(dlsym(handle, "snd_mixer_attach"));
        auto fnReg = reinterpret_cast<FnReg>(dlsym(handle, "snd_mixer_selem_register"));
        auto fnLoad = reinterpret_cast<FnLoad>(dlsym(handle, "snd_mixer_load"));
        auto fnFirst = reinterpret_cast<FnFirstElem>(dlsym(handle, "snd_mixer_first_elem"));
        auto fnNext = reinterpret_cast<FnNextElem>(dlsym(handle, "snd_mixer_elem_next"));
        auto fnName = reinterpret_cast<FnGetName>(dlsym(handle, "snd_mixer_selem_get_name"));
        auto fnHasVol = reinterpret_cast<FnHasVol>(dlsym(handle, "snd_mixer_selem_has_playback_volume"));
        auto fnRange = reinterpret_cast<FnGetRange>(dlsym(handle, "snd_mixer_selem_get_playback_volume_range"));
        fnClose = reinterpret_cast<FnClose>(dlsym(handle, "snd_mixer_close"));
        fnHandleEvents = reinterpret_cast<FnHandleEvents>(dlsym(handle, "snd_mixer_handle_events"));
        fnGetVol = reinterpret_cast<FnGetVol>(dlsym(handle, "snd_mixer_selem_get_playback_volume"));
        fnGetDbRange = reinterpret_cast<FnGetDbRange>(dlsym(handle, "snd_mixer_selem_get_playback_dB_range"));
        fnGetDb = reinterpret_cast<FnGetDb>(dlsym(handle, "snd_mixer_selem_get_playback_dB"));
        fnHasSw = reinterpret_cast<FnHasSw>(dlsym(handle, "snd_mixer_selem_has_playback_switch"));
        fnGetSw = reinterpret_cast<FnGetSw>(dlsym(handle, "snd_mixer_selem_get_playback_switch"));

        if (!fnOpen || !fnAttach || !fnReg || !fnLoad || !fnFirst || !fnNext || !fnHasVol || !fnRange || !fnGetVol || !fnClose) {
            close();
            return;
        }
        if (fnOpen(&mixer, 0) < 0 || !mixer) { close(); return; }
        const char* cards[] = {"default", "hw:0", "hw:1"};
        bool attached = false;
        for (const char* card : cards) {
            if (fnAttach(mixer, card) >= 0) { attached = true; break; }
        }
        if (!attached || fnReg(mixer, nullptr, nullptr) < 0 || fnLoad(mixer) < 0) {
            close();
            return;
        }

        // Pick the best playback volume control (prefer Playback / Master / DAC / Speaker / PCM)
        static const char* kPref[] = {"Playback", "Master", "DAC", "Speaker", "PCM", "Digital", "Headphone"};
        int bestScore = -1;
        for (void* e = fnFirst(mixer); e != nullptr; e = fnNext(e)) {
            if (!fnHasVol(e)) continue;
            long lo = 0, hi = 0;
            if (fnRange(e, &lo, &hi) < 0 || hi <= lo) continue;
            const char* nm = fnName ? fnName(e) : "";
            int score = 1;
            if (nm) {
                for (int i = 0; i < 7; ++i) {
                    if (std::strstr(nm, kPref[i])) { score = 20 - i; break; }
                }
            }
            if (score > bestScore) {
                bestScore = score;
                elem = e;
                minVol = lo;
                maxVol = hi;
            }
        }
        if (!elem) {
            close();
            return;
        }
        hasDbRange = false;
        if (fnGetDbRange && fnGetDb && fnGetDbRange(elem, &minDb, &maxDb) == 0 && maxDb > minDb) {
            hasDbRange = true;
        }
        const char* chosen = fnName ? fnName(elem) : "?";
        std::fprintf(stderr, "[audio] Volume HUD tracking ALSA control '%s' (range %ld..%ld, dB=%d:%ld..%ld)\n",
                     chosen, minVol, maxVol, hasDbRange ? 1 : 0, minDb, maxDb);
        int p = 0;
        bool m = false;
        if (readNow(p, m)) {
            lastPct = p;
            lastMuted = m;
        }
    }

    bool readNow(int& outPct, bool& outMuted) {
        if (!mixer || !elem || !fnGetVol) return false;
        if (fnHandleEvents) fnHandleEvents(mixer);
        long v = minVol;
        if (fnGetVol(elem, 0, &v) < 0) return false;
        if (v <= minVol) {
            outPct = 0;
        } else if (v >= maxVol) {
            outPct = 100;
        } else if (hasDbRange && fnGetDb) {
            long curDb = minDb;
            if (fnGetDb(elem, 0, &curDb) == 0) {
                // Standard alsamixer perceptual dB curve (matches RK817 logarithmic DAC volume!)
                double norm = std::pow(10.0, static_cast<double>(curDb - maxDb) / 6000.0);
                double minNorm = std::pow(10.0, static_cast<double>(minDb - maxDb) / 6000.0);
                double pct = (norm - minNorm) / std::max(1e-6, 1.0 - minNorm) * 100.0;
                outPct = std::clamp(static_cast<int>(std::lround(pct)), 0, 100);
            } else {
                long span = std::max(1L, maxVol - minVol);
                outPct = std::clamp(static_cast<int>(((v - minVol) * 100L + span / 2) / span), 0, 100);
            }
        } else {
            long span = std::max(1L, maxVol - minVol);
            outPct = std::clamp(static_cast<int>(((v - minVol) * 100L + span / 2) / span), 0, 100);
        }
        outMuted = (outPct == 0);
        if (fnHasSw && fnGetSw && fnHasSw(elem)) {
            int sw = 1;
            if (fnGetSw(elem, 0, &sw) >= 0 && sw == 0) outMuted = true;
        }
        return true;
    }

    bool pollChanged(int& outPct, bool& outMuted) {
        if (!initialized) init();
        int p = 0;
        bool m = false;
        if (!readNow(p, m)) return false;
        if (lastPct < 0) {
            lastPct = p;
            lastMuted = m;
            return false;
        }
        if (p != lastPct || m != lastMuted) {
            lastPct = p;
            lastMuted = m;
            outPct = p;
            outMuted = m;
            return true;
        }
        return false;
    }

    void close() {
        if (mixer && fnClose) fnClose(mixer);
        mixer = nullptr;
        elem = nullptr;
        if (handle) dlclose(handle);
        handle = nullptr;
    }
};

std::string GetClockText() {
    std::time_t now = std::time(nullptr);
    std::tm tmBuf{};
    localtime_r(&now, &tmBuf);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", tmBuf.tm_hour, tmBuf.tm_min);
    return buf;
}

const char* GetTimeGreeting(Lang l) {
    std::time_t now = std::time(nullptr);
    std::tm tmBuf{};
    localtime_r(&now, &tmBuf);
    int h = tmBuf.tm_hour;
    if (h >= 5 && h < 12) return Tr(l, "Bom dia", "Good morning", "Buenos días", "Доброе утро", "Bonjour", "Guten Morgen");
    if (h >= 12 && h < 18) return Tr(l, "Boa tarde", "Good afternoon", "Buenas tardes", "Добрый день", "Bon après-midi", "Guten Tag");
    return Tr(l, "Boa noite", "Good evening", "Buenas noches", "Добрый вечер", "Bonsoir", "Guten Abend");
}

// -------------------- DOMAIN & UTF8 HELPERS --------------------
std::string ExtractDomain(const std::string& url) {
    size_t pos = url.find("://");
    size_t start = (pos == std::string::npos) ? 0 : pos + 3;
    size_t end = url.find_first_of("/:?#", start);
    std::string host = (end == std::string::npos) ? url.substr(start) : url.substr(start, end - start);
    for (char& c : host) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return host;
}

std::string SanitizeFilename(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_') out.push_back(c);
        else out.push_back('_');
    }
    return out.empty() ? "default" : out;
}

std::string TruncateUtf8(const std::string& s, size_t maxChars) {
    size_t count = 0;
    size_t i = 0;
    while (i < s.size() && count < maxChars) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t step = 1;
        if ((c & 0xE0) == 0xC0) step = 2;
        else if ((c & 0xF0) == 0xE0) step = 3;
        else if ((c & 0xF8) == 0xF0) step = 4;
        if (i + step > s.size()) break;
        i += step;
        count++;
    }
    if (i < s.size()) return s.substr(0, i) + "...";
    return s;
}

void PopLastUtf8Char(std::string& s) {
    while (!s.empty()) {
        unsigned char c = static_cast<unsigned char>(s.back());
        s.pop_back();
        if ((c & 0xC0) != 0x80) break;
    }
}

std::vector<uint32_t> DecodeUtf8Codepoints(const std::string& s) {
    std::vector<uint32_t> out;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0;
        if (c < 0x80) {
            cp = c;
            i += 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
            cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
            cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(s[i + 2]) & 0x3F);
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
            cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
                 ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(s[i + 3]) & 0x3F);
            i += 4;
        } else {
            i += 1;
            continue;
        }
        out.push_back(cp);
    }
    return out;
}

// -------------------- EVDEV TOUCHSCREEN --------------------
static bool TestBit(const unsigned long* array, int bit) {
    return (array[bit / (8 * sizeof(unsigned long))] >> (bit % (8 * sizeof(unsigned long)))) & 1UL;
}

struct EvdevGamepad {
    int fd = -1;
    std::string path;
    std::string name;
    int absMin[ABS_MAX + 1] = {};
    int absMax[ABS_MAX + 1] = {};
    int lx = 0, ly = 0, rx = 0, ry = 0;
    int hatX = 0, hatY = 0;
    bool l2Down = false, r2Down = false;
};

static EvdevGamepad OpenEvdevGamepad() {
    EvdevGamepad gp;
    for (int i = 0; i < 20; ++i) {
        std::string path = "/dev/input/event" + std::to_string(i);
        int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;

        unsigned long evBits[(EV_MAX + 8 * sizeof(unsigned long) - 1) / (8 * sizeof(unsigned long))] = {};
        if (::ioctl(fd, EVIOCGBIT(0, sizeof(evBits)), evBits) < 0 || !TestBit(evBits, EV_KEY)) {
            ::close(fd);
            continue;
        }
        unsigned long keyBits[(KEY_MAX + 8 * sizeof(unsigned long) - 1) / (8 * sizeof(unsigned long))] = {};
        ::ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyBits)), keyBits);
        if (TestBit(keyBits, BTN_TOUCH) || (!TestBit(keyBits, BTN_SOUTH) && !TestBit(keyBits, BTN_EAST))) {
            ::close(fd);
            continue;
        }

        char nameBuf[128] = {};
        ::ioctl(fd, EVIOCGNAME(sizeof(nameBuf)), nameBuf);
        gp.fd = fd;
        gp.path = path;
        gp.name = nameBuf;
        for (int a : {ABS_X, ABS_Y, ABS_Z, ABS_RZ}) {
            struct input_absinfo ai{};
            if (::ioctl(fd, EVIOCGABS(a), &ai) == 0 && ai.maximum > ai.minimum) {
                gp.absMin[a] = ai.minimum;
                gp.absMax[a] = ai.maximum;
            } else {
                gp.absMin[a] = -32768;
                gp.absMax[a] = 32767;
            }
        }
        std::fprintf(stderr, "[pad] Direct evdev gamepad: %s (%s)\n", gp.path.c_str(), gp.name.c_str());
        return gp;
    }
    return gp;
}

static int NormalizeEvdevAxis(int raw, int mn, int mx) {
    if (mx <= mn) return 0;
    double norm = (2.0 * (static_cast<double>(raw) - mn) / static_cast<double>(mx - mn)) - 1.0;
    return std::clamp(static_cast<int>(norm * 32767.0), -32767, 32767);
}

struct TouchDevice {
    int fd = -1;
    std::string path;
    std::string name;
    std::string sysPath;
    bool useMt = false;
    int minX = 0, maxX = 640;
    int minY = 0, maxY = 480;
    int curX = 0, curY = 0;
    bool down = false;
    bool prevDown = false;
    bool dirty = false;
    bool isTopPanel = false;
};

std::vector<TouchDevice> OpenTouchDevices() {
    std::vector<TouchDevice> devs;
    for (int i = 0; i < 20; ++i) {
        std::string path = "/dev/input/event" + std::to_string(i);
        int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;

        unsigned long evBits[(EV_MAX + 8 * sizeof(unsigned long) - 1) / (8 * sizeof(unsigned long))] = {};
        if (::ioctl(fd, EVIOCGBIT(0, sizeof(evBits)), evBits) < 0 ||
            !TestBit(evBits, EV_ABS) || !TestBit(evBits, EV_KEY)) {
            ::close(fd);
            continue;
        }

        unsigned long keyBits[(KEY_MAX + 8 * sizeof(unsigned long) - 1) / (8 * sizeof(unsigned long))] = {};
        ::ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyBits)), keyBits);
        if (!TestBit(keyBits, BTN_TOUCH)) {
            ::close(fd);
            continue;
        }

        unsigned long absBits[(ABS_MAX + 8 * sizeof(unsigned long) - 1) / (8 * sizeof(unsigned long))] = {};
        ::ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absBits)), absBits);

        bool hasMt = TestBit(absBits, ABS_MT_POSITION_X) && TestBit(absBits, ABS_MT_POSITION_Y);
        bool hasSt = TestBit(absBits, ABS_X) && TestBit(absBits, ABS_Y);
        if (!hasMt && !hasSt) {
            ::close(fd);
            continue;
        }

        char nameBuf[128] = "unknown";
        ::ioctl(fd, EVIOCGNAME(sizeof(nameBuf)), nameBuf);

        std::error_code ec;
        std::string sysPath = fs::canonical("/sys/class/input/event" + std::to_string(i) + "/device", ec).string();

        struct input_absinfo absX{}, absY{};
        ::ioctl(fd, EVIOCGABS(hasMt ? ABS_MT_POSITION_X : ABS_X), &absX);
        ::ioctl(fd, EVIOCGABS(hasMt ? ABS_MT_POSITION_Y : ABS_Y), &absY);

        TouchDevice td;
        td.fd = fd;
        td.path = path;
        td.name = nameBuf;
        td.sysPath = sysPath;
        td.useMt = hasMt;
        td.minX = absX.minimum;
        td.maxX = (absX.maximum > absX.minimum) ? absX.maximum : g_panelW;
        td.minY = absY.minimum;
        td.maxY = (absY.maximum > absY.minimum) ? absY.maximum : g_panelH;
        devs.push_back(std::move(td));
    }

    // Permanent RG DS DTB hardware mapping: fe5c0000 = top, fe5e0000 = bottom
    bool matchedHardware = false;
    for (auto& td : devs) {
        if (td.sysPath.find("fe5c0000") != std::string::npos) {
            td.isTopPanel = true;
            matchedHardware = true;
        } else if (td.sysPath.find("fe5e0000") != std::string::npos) {
            td.isTopPanel = false;
            matchedHardware = true;
        }
    }

    if (!matchedHardware) {
        std::sort(devs.begin(), devs.end(), [](const TouchDevice& a, const TouchDevice& b) {
            if (a.sysPath != b.sysPath) return a.sysPath < b.sysPath;
            return a.path < b.path;
        });
        if (devs.size() == 1) {
            devs[0].isTopPanel = false;
        } else if (devs.size() >= 2) {
            devs[0].isTopPanel = true;
            devs[1].isTopPanel = false;
        }
    }

    for (size_t i = 0; i < devs.size(); ++i) {
        std::fprintf(stderr, "[touch] #%zu %s (%s | sys=%s) panel=%s\n",
                     i, devs[i].path.c_str(), devs[i].name.c_str(),
                     devs[i].sysPath.c_str(), devs[i].isTopPanel ? "TOP" : "BOTTOM");
    }
    return devs;
}

struct AppState;
static void DispatchTopTouch(AppState& app, float x, float y, bool down, bool prevDown);
static void MarkUserActivity(AppState& app);
static void MarkBottomDirty(AppState& app, int frames = 3);
static bool WakeCinemaModeIfActive(AppState& app, bool down, bool prevDown);

void PollTouchDevices(std::vector<TouchDevice>& devs, AppState& app) {
    ImGuiIO& io = ImGui::GetIO();
    for (auto& td : devs) {
        struct input_event ev{};
        bool bottomPressedThisFrame = false;
        while (::read(td.fd, &ev, sizeof(ev)) == sizeof(ev)) {
            if (ev.type == EV_ABS) {
                if ((td.useMt && ev.code == ABS_MT_POSITION_X) || (!td.useMt && ev.code == ABS_X)) {
                    td.curX = ev.value;
                    td.dirty = true;
                } else if ((td.useMt && ev.code == ABS_MT_POSITION_Y) || (!td.useMt && ev.code == ABS_Y)) {
                    td.curY = ev.value;
                    td.dirty = true;
                } else if (td.useMt && ev.code == ABS_MT_TRACKING_ID) {
                    td.down = (ev.value >= 0);
                    td.dirty = true;
                }
            } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
                td.down = (ev.value != 0);
                td.dirty = true;
            } else if (ev.type == EV_SYN && ev.code == SYN_REPORT && td.dirty) {
                td.dirty = false;
                MarkUserActivity(app);
                float nx = static_cast<float>(td.curX - td.minX) / static_cast<float>(td.maxX - td.minX);
                float ny = static_cast<float>(td.curY - td.minY) / static_cast<float>(td.maxY - td.minY);
                nx = std::clamp(nx, 0.0f, 1.0f);
                ny = std::clamp(ny, 0.0f, 1.0f);
                const bool routeToWeb = g_swapScreens ? !td.isTopPanel : td.isTopPanel;
                if (routeToWeb) {
                    float px = nx * static_cast<float>(g_panelW);
                    float py = ny * static_cast<float>(g_panelH);
                    DispatchTopTouch(app, px, py, td.down, td.prevDown);
                    td.prevDown = td.down;
                } else {
                    bool prevDown = td.prevDown;
                    td.prevDown = td.down;
                    if (WakeCinemaModeIfActive(app, td.down, prevDown)) continue;
                    MarkBottomDirty(app, 8);
                    float px = (g_dualWindows ? 0.0f : static_cast<float>(g_panelW)) + nx * static_cast<float>(g_panelW);
                    float py = ny * static_cast<float>(g_panelH);
                    io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
                    io.AddMousePosEvent(px, py);
                    io.AddMouseButtonEvent(0, td.down);
                    if (td.down != prevDown) {
                        // Separate press and release across frames so Dear ImGui input trickling always registers Hovered -> Active -> Clicked!
                        break;
                    }
                }
            }
        }
        const bool routeToWebHold = g_swapScreens ? !td.isTopPanel : td.isTopPanel;
        if (!routeToWebHold && td.down) {
            // Keep bottom screen live for the entire duration a finger is held down (even stationary) so ImGui never loses ActiveId!
            MarkBottomDirty(app, 8);
        }
        (void)bottomPressedThisFrame;
    }
}

// -------------------- IMGUI TOUCH DRAG-TO-SCROLL HELPER --------------------
struct ChildTouchScrollState {
    bool tracking = false;
    bool dragging = false;
    ImVec2 startPos{0, 0};
    ImVec2 lastPos{0, 0};
    float velX = 0.0f;
    float velY = 0.0f;
};

static std::unordered_map<ImGuiID, ChildTouchScrollState> g_childScrollStates;

void HandleTouchDragScroll(AppState& app, bool allowVertical = true, bool allowHorizontal = false) {
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    if (!win) return;
    ImGuiIO& io = ImGui::GetIO();
    auto& st = g_childScrollStates[win->ID];

    bool hovered = ImGui::IsWindowHovered(
        ImGuiHoveredFlags_AllowWhenBlockedByActiveItem | ImGuiHoveredFlags_ChildWindows
    );

    if (hovered && ImGui::IsMouseClicked(0)) {
        // Avoid hijacking the scrollbar thumb itself
        bool nearRightBar = allowVertical && (win->ScrollMax.y > 0.0f) &&
                            (io.MousePos.x >= win->Rect().Max.x - Sx(18.0f));
        bool nearBottomBar = allowHorizontal && (win->ScrollMax.x > 0.0f) &&
                             (io.MousePos.y >= win->Rect().Max.y - Sx(16.0f));
        if (!nearRightBar && !nearBottomBar) {
            st.tracking = true;
            st.dragging = false;
            st.startPos = io.MousePos;
            st.lastPos = io.MousePos;
            st.velX = 0.0f;
            st.velY = 0.0f;
        }
    }

    if (st.tracking) {
        if (ImGui::IsMouseDown(0)) {
            float totalDx = io.MousePos.x - st.startPos.x;
            float totalDy = io.MousePos.y - st.startPos.y;
            float dx = io.MousePos.x - st.lastPos.x;
            float dy = io.MousePos.y - st.lastPos.y;

            if (!st.dragging) {
                bool crossedV = allowVertical && (std::abs(totalDy) > Sx(9.0f));
                bool crossedH = allowHorizontal && (std::abs(totalDx) > Sx(9.0f));
                if (crossedV || crossedH) {
                    st.dragging = true;
                    // Cancel any active button press underneath so releasing after scrolling won't click it!
                    ImGui::ClearActiveID();
                }
            }

            if (st.dragging) {
                ImGui::ClearActiveID();
                if (allowVertical && std::abs(dy) > 0.1f) {
                    float nextY = std::clamp(win->Scroll.y - dy, 0.0f, win->ScrollMax.y);
                    ImGui::SetScrollY(nextY);
                    st.velY = st.velY * 0.45f + (-dy) * 0.55f;
                }
                if (allowHorizontal && std::abs(dx) > 0.1f) {
                    float nextX = std::clamp(win->Scroll.x - dx, 0.0f, win->ScrollMax.x);
                    ImGui::SetScrollX(nextX);
                    st.velX = st.velX * 0.45f + (-dx) * 0.55f;
                }
                MarkUserActivity(app);
                MarkBottomDirty(app, 3);
            }
            st.lastPos = io.MousePos;
        } else {
            if (st.dragging) {
                ImGui::ClearActiveID();
                st.velX = std::clamp(st.velX * 1.15f, -40.0f, 40.0f);
                st.velY = std::clamp(st.velY * 1.15f, -45.0f, 45.0f);
            }
            st.tracking = false;
            st.dragging = false;
        }
    } else {
        // Gentle kinetic momentum after finger release
        if (allowVertical && std::abs(st.velY) > 0.35f) {
            float nextY = std::clamp(win->Scroll.y + st.velY, 0.0f, win->ScrollMax.y);
            ImGui::SetScrollY(nextY);
            st.velY *= 0.89f;
            if (nextY <= 0.0f || nextY >= win->ScrollMax.y) st.velY = 0.0f;
            MarkUserActivity(app);
            MarkBottomDirty(app, 2);
        } else {
            st.velY = 0.0f;
        }

        if (allowHorizontal && std::abs(st.velX) > 0.35f) {
            float nextX = std::clamp(win->Scroll.x + st.velX, 0.0f, win->ScrollMax.x);
            ImGui::SetScrollX(nextX);
            st.velX *= 0.89f;
            if (nextX <= 0.0f || nextX >= win->ScrollMax.x) st.velX = 0.0f;
            MarkUserActivity(app);
            MarkBottomDirty(app, 2);
        } else {
            st.velX = 0.0f;
        }
    }
}

// -------------------- FAVICON & DOWNLOADS --------------------
struct FaviconEntry {
    GLuint texId = 0;
    bool requested = false;
    bool readyToUpload = false;
    std::vector<uint8_t> rgba;
};

struct FaviconFetchCtx {
    AppState* app;
    std::string domain;
};

struct DownloadItem {
    std::string filename;
    std::string destination;
    double progress = 0.0;
    bool finished = false;
    bool failed = false;
};

enum class DeckMode {
    Keyboard,
    Library,
    Settings
};

enum class LibrarySubTab {
    Bookmarks,
    History,
    Downloads
};

enum class KbLayer {
    Alpha,
    Sym,
    Accents,
    Cyrillic,
    CyrillicExtra
};

enum class TabLifecycleState {
    UNINITIALIZED = 0,
    STARTING,
    READY_FIRST_FRAME,
    RECYCLING,
    HIBERNATED,
    ERROR
};

struct Bookmark {
    std::string title;
    std::string url;
    BookmarkUaMode uaMode = BookmarkUaMode::Default;
    bool autoReader = false;
    bool noJs = false;
};

struct WebTab {
    int id = 0;
    std::string title = "Nova Aba";
    std::string url;
    int zoomPct = 80;
    uint32_t zoomApplyAtMs = 0;
    bool zoomDirty = false;
    bool loading = true;
    bool loadFinished = false;
    double loadProgress = 0.0;
    bool is_hibernated = false;
    uint32_t lastActiveMs = 0;
    bool showStartPage = false;
    bool startPageLoading = false;
    uint32_t startPageNavStartMs = 0;
    uint32_t startPageFinishAtMs = 0;
    int crashCount = 0;
    uint32_t lastCrashMs = 0;
    bool intentionalRecycle = false;
    bool blockOldProcessCommits = false;
    uint64_t generation = 1;
    TabLifecycleState state = TabLifecycleState::UNINITIALIZED;
    BookmarkUaMode uaOverride = BookmarkUaMode::Default;
    bool hasSiteColor = false;
    ImVec4 siteColor = ImVec4(0.0f, 0.0f, 0.0f, 1.0f);
    bool readerModeActive = false;
    bool pendingAutoReader = false;
    bool jsDisabled = false;
    std::string readerOrigUrl;

    struct wpe_view_backend_exportable_fdo* exportable = nullptr;
    struct wpe_view_backend_dmabuf_pool_fdo* dmabufPool = nullptr;
    struct wpe_view_backend* wpeBackend = nullptr;
    WebKitWebView* webView = nullptr;

    GLuint texId = 0;
    std::vector<uint32_t> rgbaBuf;
    bool texDirty = false;
    bool hasValidFrame = false;
    int framesReceived = 0;

    struct wpe_fdo_egl_exported_image* currentEglImg = nullptr;
    struct wpe_fdo_egl_exported_image* pendingEglImg = nullptr;
    struct wpe_fdo_egl_exported_image* retiredEglImg = nullptr;
    struct wpe_dmabuf_pool_entry* currentDmabufEntry = nullptr;
    struct wpe_dmabuf_pool_entry* pendingDmabufEntry = nullptr;
    struct wpe_dmabuf_pool_entry* retiredDmabufEntry = nullptr;
    bool eglImgDirty = false;
    bool needsFrameComplete = false;
};

static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC g_glEGLImageTargetTexture2DOES = nullptr;
static PFNEGLCREATEIMAGEKHRPROC g_eglCreateImageKHR = nullptr;
static PFNEGLDESTROYIMAGEKHRPROC g_eglDestroyImageKHR = nullptr;
static EGLDisplay g_eglDpy = EGL_NO_DISPLAY;
static bool g_hasDmabufModifiers = false;
static int g_drmRenderFd = -1;
static struct gbm_device* g_gbmDev = nullptr;
static bool g_hasBgraExt = false;
static std::mutex g_dmabufMtx;
static std::unordered_set<WebTab*> g_liveTabs;

struct DmabufEntryData {
    struct gbm_bo* bo = nullptr;
    int fd = -1;
    EGLImageKHR eglImg = EGL_NO_IMAGE_KHR;
    uint64_t generation = 0;
};

static constexpr const char* kStateLockPath = "/tmp/banana_state.lock";

static void WriteStateLock(const char* stage) {
    std::ofstream f(kStateLockPath, std::ios::trunc);
    if (f && stage) f << stage << "\n";
}

static std::string ReadStateLock() {
    std::ifstream f(kStateLockPath);
    std::string s;
    if (f) std::getline(f, s);
    return s;
}

static void ClearStateLock() {
    std::error_code ec;
    fs::remove(kStateLockPath, ec);
}

static void SafeReleaseDmabufEntry(struct wpe_view_backend_dmabuf_pool_fdo* pool,
                                   struct wpe_dmabuf_pool_entry* entry,
                                   uint64_t expectedGen) {
    if (!pool || !entry) return;
    auto* ed = static_cast<DmabufEntryData*>(wpe_dmabuf_pool_entry_get_user_data(entry));
    if (!ed || ed->generation != expectedGen) return;
    if (*reinterpret_cast<void* const*>(entry) == nullptr) return;
    wpe_view_backend_dmabuf_pool_fdo_dispatch_release_entry(pool, entry);
}

static struct wpe_dmabuf_pool_entry* OnDmabufCreateEntry(void* data) {
    if (!g_gbmDev || g_eglDpy == EGL_NO_DISPLAY || !g_eglCreateImageKHR) return nullptr;

    struct gbm_bo* bo = nullptr;
    int fd = -1;
    uint32_t stride = 0;
    uint32_t offset = 0;
    uint64_t mod = DRM_FORMAT_MOD_INVALID;
    EGLImageKHR img = EGL_NO_IMAGE_KHR;

    auto tryAllocAndImport = [&](uint32_t gbmFlags) -> bool {
        struct gbm_bo* candBo = gbm_bo_create(
            g_gbmDev, static_cast<uint32_t>(g_webW), static_cast<uint32_t>(g_webH),
            GBM_FORMAT_XRGB8888, gbmFlags);
        if (!candBo) return false;
        int candFd = gbm_bo_get_fd(candBo);
        if (candFd < 0) {
            gbm_bo_destroy(candBo);
            return false;
        }
        uint32_t candStride = gbm_bo_get_stride(candBo);
        uint32_t candOffset = gbm_bo_get_offset(candBo, 0);
        uint64_t candMod = gbm_bo_get_modifier(candBo);

        EGLint attribs[24];
        int ai = 0;
        attribs[ai++] = EGL_WIDTH;                     attribs[ai++] = g_webW;
        attribs[ai++] = EGL_HEIGHT;                    attribs[ai++] = g_webH;
        attribs[ai++] = EGL_LINUX_DRM_FOURCC_EXT;      attribs[ai++] = DRM_FORMAT_XRGB8888;
        attribs[ai++] = EGL_DMA_BUF_PLANE0_FD_EXT;     attribs[ai++] = candFd;
        attribs[ai++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT; attribs[ai++] = static_cast<EGLint>(candOffset);
        attribs[ai++] = EGL_DMA_BUF_PLANE0_PITCH_EXT;  attribs[ai++] = static_cast<EGLint>(candStride);
        if (g_hasDmabufModifiers && candMod != DRM_FORMAT_MOD_INVALID) {
            attribs[ai++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT; attribs[ai++] = static_cast<EGLint>(candMod & 0xFFFFFFFFu);
            attribs[ai++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT; attribs[ai++] = static_cast<EGLint>((candMod >> 32) & 0xFFFFFFFFu);
        }
        attribs[ai++] = EGL_NONE;

        EGLImageKHR candImg = g_eglCreateImageKHR(g_eglDpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attribs);
        if (candImg == EGL_NO_IMAGE_KHR) {
            ::close(candFd);
            gbm_bo_destroy(candBo);
            return false;
        }
        bo = candBo;
        fd = candFd;
        stride = candStride;
        offset = candOffset;
        mod = candMod;
        img = candImg;
        return true;
    };

    // Prefer Mali-G52 native hardware-tiled / AFBC GPU layout first (25-40% less memory bandwidth than linear!),
    // with automatic fallback to linear if needed.
    if (!tryAllocAndImport(GBM_BO_USE_RENDERING)) {
        if (!tryAllocAndImport(GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR)) {
            std::fprintf(stderr, "[dmabuf] gbm_bo_create + eglCreateImageKHR failed (%dx%d)\n", g_webW, g_webH);
            return nullptr;
        }
    }
    static bool s_loggedMod = false;
    if (!s_loggedMod) {
        s_loggedMod = true;
        std::fprintf(stderr, "[dmabuf] Allocated %dx%d pool buffer (stride=%u mod=0x%llx)\n",
                     g_webW, g_webH, stride, static_cast<unsigned long long>(mod));
    }

    int entryFd = ::dup(fd);
    if (entryFd < 0) {
        g_eglDestroyImageKHR(g_eglDpy, img);
        ::close(fd);
        gbm_bo_destroy(bo);
        return nullptr;
    }

    struct wpe_dmabuf_pool_entry_init init{};
    init.width = static_cast<uint32_t>(g_webW);
    init.height = static_cast<uint32_t>(g_webH);
    init.format = DRM_FORMAT_XRGB8888;
    init.num_planes = 1;
    init.fds[0] = entryFd;
    init.strides[0] = stride;
    init.offsets[0] = offset;
    init.modifiers[0] = (mod != DRM_FORMAT_MOD_INVALID) ? mod : DRM_FORMAT_MOD_LINEAR;

    struct wpe_dmabuf_pool_entry* entry = wpe_dmabuf_pool_entry_create(&init);
    if (!entry) {
        ::close(entryFd);
        g_eglDestroyImageKHR(g_eglDpy, img);
        ::close(fd);
        gbm_bo_destroy(bo);
        return nullptr;
    }
    uint64_t entryGen = 0;
    {
        std::lock_guard<std::mutex> lk(g_dmabufMtx);
        auto* tab = static_cast<WebTab*>(data);
        if (tab && g_liveTabs.count(tab)) entryGen = tab->generation;
    }
    auto* ed = new DmabufEntryData{bo, fd, img, entryGen};
    wpe_dmabuf_pool_entry_set_user_data(entry, ed);
    return entry;
}

static void OnDmabufDestroyEntry(void* data, struct wpe_dmabuf_pool_entry* entry) {
    if (!entry) return;
    {
        std::lock_guard<std::mutex> lk(g_dmabufMtx);
        auto* tab = static_cast<WebTab*>(data);
        if (tab && g_liveTabs.count(tab)) {
            if (tab->pendingDmabufEntry == entry) tab->pendingDmabufEntry = nullptr;
            if (tab->retiredDmabufEntry == entry) tab->retiredDmabufEntry = nullptr;
            if (tab->currentDmabufEntry == entry) {
                tab->currentDmabufEntry = nullptr;
                tab->hasValidFrame = false;
            }
        }
    }
    auto* ed = static_cast<DmabufEntryData*>(wpe_dmabuf_pool_entry_get_user_data(entry));
    if (ed) {
        if (ed->eglImg != EGL_NO_IMAGE_KHR && g_eglDestroyImageKHR && g_eglDpy != EGL_NO_DISPLAY) {
            g_eglDestroyImageKHR(g_eglDpy, ed->eglImg);
        }
        if (ed->fd >= 0) ::close(ed->fd);
        if (ed->bo) gbm_bo_destroy(ed->bo);
        delete ed;
    }
    wpe_dmabuf_pool_entry_destroy(entry);
}

static void OnDmabufCommitEntry(void* data, struct wpe_dmabuf_pool_entry* entry) {
    struct wpe_dmabuf_pool_entry* toRelease = nullptr;
    struct wpe_view_backend_dmabuf_pool_fdo* pool = nullptr;
    uint64_t curGen = 0;
    bool firstFrame = false;
    {
        std::lock_guard<std::mutex> lk(g_dmabufMtx);
        auto* tab = static_cast<WebTab*>(data);
        if (!tab || !g_liveTabs.count(tab) || !tab->dmabufPool || tab->blockOldProcessCommits) return;
        curGen = tab->generation;
        if (auto* ed = static_cast<DmabufEntryData*>(wpe_dmabuf_pool_entry_get_user_data(entry))) {
            ed->generation = curGen;
        }
        if (tab->pendingDmabufEntry) {
            toRelease = tab->pendingDmabufEntry;
            pool = tab->dmabufPool;
        }
        tab->pendingDmabufEntry = entry;
        tab->eglImgDirty = true;
        tab->hasValidFrame = true;
        tab->state = TabLifecycleState::READY_FIRST_FRAME;
        tab->needsFrameComplete = true;
        tab->framesReceived++;
        firstFrame = (tab->framesReceived == 1);
    }
    if (toRelease && pool) {
        SafeReleaseDmabufEntry(pool, toRelease, curGen);
    }
    if (firstFrame) {
        ClearStateLock();
        std::fprintf(stderr, "[wpe] First ZERO-COPY DMA-BUF Pool frame received: %dx%d!\n", g_webW, g_webH);
    }
}

static const struct wpe_view_backend_dmabuf_pool_fdo_client kDmabufPoolClient = {
    OnDmabufCreateEntry, OnDmabufDestroyEntry, OnDmabufCommitEntry, nullptr, nullptr, nullptr, nullptr
};

// Workaround for upstream libWPEBackend-fdo 1.16.0 double-free bug in wpe_view_backend_dmabuf_pool_fdo_destroy
// (upstream calls wpe_view_backend_destroy(pool->backend) twice in a row at +0x18 and +0x20, causing SIGSEGV on tab close!).
struct RawWpeDmabufPoolFdo {
    void* clientBundle;
    struct wpe_view_backend* backend;
};

static void SafeDestroyDmabufPool(gpointer rawPtr) {
    if (!rawPtr) return;
    auto* raw = static_cast<RawWpeDmabufPoolFdo*>(rawPtr);
    if (raw->backend) {
        wpe_view_backend_destroy(raw->backend);
        raw->backend = nullptr;
    }
    if (raw->clientBundle) {
        auto** vtable = *reinterpret_cast<void***>(raw->clientBundle);
        using DeletingDtor = void (*)(void*);
        reinterpret_cast<DeletingDtor>(vtable[1])(raw->clientBundle);
        raw->clientBundle = nullptr;
    }
    ::operator delete(raw);
}

static void CrashSignalHandler(int sig, siginfo_t* info, void*) {
    const char* name = (sig == SIGSEGV) ? "SIGSEGV"
                     : (sig == SIGABRT) ? "SIGABRT"
                     : (sig == SIGBUS)  ? "SIGBUS"
                     : (sig == SIGILL)  ? "SIGILL"
                     : (sig == SIGFPE)  ? "SIGFPE" : "SIGNAL";
    char hdr[192];
    int n = std::snprintf(hdr, sizeof(hdr), "\n=== CRASH %s (%d) addr=%p ===\n",
                          name, sig, info ? info->si_addr : nullptr);
    if (n > 0) (void)::write(STDERR_FILENO, hdr, static_cast<size_t>(n));
    void* frames[32];
    int cnt = backtrace(frames, 32);
    if (cnt > 0) backtrace_symbols_fd(frames, cnt, STDERR_FILENO);
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

static void InstallCrashHandler() {
    struct sigaction sa{};
    sa.sa_sigaction = CrashSignalHandler;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, nullptr);
    sigaction(SIGABRT, &sa, nullptr);
    sigaction(SIGBUS,  &sa, nullptr);
    sigaction(SIGILL,  &sa, nullptr);
    sigaction(SIGFPE,  &sa, nullptr);
}

static void OnExportFdoEglImage(void* data, struct wpe_fdo_egl_exported_image* image) {
    auto* tab = static_cast<WebTab*>(data);
    if (tab->pendingEglImg) {
        wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(tab->exportable, tab->pendingEglImg);
    }
    tab->pendingEglImg = image;
    tab->eglImgDirty = true;
    tab->hasValidFrame = true;
    tab->state = TabLifecycleState::READY_FIRST_FRAME;
    tab->needsFrameComplete = true; // paced to VSync after SDL_GL_SwapWindow!
    tab->framesReceived++;
    if (tab->framesReceived == 1) {
        ClearStateLock();
        std::fprintf(stderr, "[wpe] First HW EGLImage frame received: %ux%u\n",
                     wpe_fdo_egl_exported_image_get_width(image),
                     wpe_fdo_egl_exported_image_get_height(image));
    }
}

static void OnExportShmBuffer(void* data, struct wpe_fdo_shm_exported_buffer* buffer) {
    auto* tab = static_cast<WebTab*>(data);
    struct wl_shm_buffer* shm = wpe_fdo_shm_exported_buffer_get_shm_buffer(buffer);
    if (shm) {
        wl_shm_buffer_begin_access(shm);
        const auto* src = static_cast<const uint8_t*>(wl_shm_buffer_get_data(shm));
        int w = wl_shm_buffer_get_width(shm);
        int h = wl_shm_buffer_get_height(shm);
        int stride = wl_shm_buffer_get_stride(shm);

        if (src && w > 0 && h > 0) {
            size_t needed = static_cast<size_t>(g_webW) * g_webH;
            if (tab->rgbaBuf.size() < needed) tab->rgbaBuf.assign(needed, 0xFFFFFFFFu);
            int copyW = std::min(w, g_webW);
            int copyH = std::min(h, g_webH);
            if (g_hasBgraExt && stride == g_webW * 4 && copyW == g_webW) {
                std::memcpy(tab->rgbaBuf.data(), src, static_cast<size_t>(copyH) * g_webW * 4);
            } else if (g_hasBgraExt) {
                for (int y = 0; y < copyH; ++y) {
                    std::memcpy(&tab->rgbaBuf[y * g_webW], src + y * stride, static_cast<size_t>(copyW) * 4);
                }
            } else {
                for (int y = 0; y < copyH; ++y) {
                    const auto* row = reinterpret_cast<const uint32_t*>(src + y * stride);
                    uint32_t* dst = &tab->rgbaBuf[y * g_webW];
                    for (int x = 0; x < copyW; ++x) {
                        uint32_t p = row[x];
                        dst[x] = (p & 0xFF00FF00u) | ((p & 0x000000FFu) << 16) | ((p & 0x00FF0000u) >> 16);
                    }
                }
            }
            tab->texDirty = true;
            tab->hasValidFrame = true;
            tab->state = TabLifecycleState::READY_FIRST_FRAME;
            tab->framesReceived++;
            if (tab->framesReceived == 1) {
                ClearStateLock();
                std::fprintf(stderr, "[wpe] First SHM frame received: %dx%d (stride=%d)\n", w, h, stride);
            }
        }
        wl_shm_buffer_end_access(shm);
    }

    wpe_view_backend_exportable_fdo_dispatch_release_shm_exported_buffer(tab->exportable, buffer);
    tab->needsFrameComplete = true;
}

static const struct wpe_view_backend_exportable_fdo_client kFdoClient = {
    nullptr, nullptr, OnExportShmBuffer, nullptr, nullptr
};

static const struct wpe_view_backend_exportable_fdo_egl_client kFdoEglClient = {
    nullptr, OnExportFdoEglImage, OnExportShmBuffer, nullptr, nullptr
};

static void OnUriChanged(WebKitWebView* view, GParamSpec*, gpointer userData);
static void OnTitleChanged(WebKitWebView* view, GParamSpec*, gpointer userData);
static void OnProgressChanged(WebKitWebView* view, GParamSpec*, gpointer userData);
static void OnLoadFailed(WebKitWebView*, WebKitLoadEvent, gchar* failingUri, GError* error, gpointer);
static void OnWebProcessTerminated(WebKitWebView*, WebKitWebProcessTerminationReason reason, gpointer);
static void OnLoadChanged(WebKitWebView* view, WebKitLoadEvent event, gpointer userData);
static void OnFaviconFetched(GObject* source, GAsyncResult* res, gpointer userData);
static void OnAvatarFetched(GObject* source, GAsyncResult* res, gpointer userData);
static void OnDownloadStarted(WebKitNetworkSession*, WebKitDownload* download, gpointer userData);

struct RectF {
    float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    bool contains(float x, float y) const { return x >= x1 && x <= x2 && y >= y1 && y <= y2; }
};

struct AppState {
    std::string dataDir = "./userdata";
    std::string favDir = "./userdata/favicons";
    std::string downloadDir = "/data/Downloads";

    WebKitWebContext* webContext = nullptr;
    WebKitNetworkSession* networkSession = nullptr;
    WebKitWebsiteDataManager* dataManager = nullptr; // owned by networkSession
    WebKitUserContentManager* contentManager = nullptr;
    WebKitUserContentFilterStore* filterStore = nullptr;
    WebKitUserContentFilter* adBlockFilter = nullptr;
    WebKitUserContentFilter* lowRamFilter = nullptr;
    WebKitUserScript* lowRamMediaScript = nullptr;
    WebKitUserStyleSheet* baseUxStyle = nullptr;
    WebKitUserStyleSheet* globalPerfStyle = nullptr;
    WebKitUserScript* baseUxScript = nullptr;
    WebKitUserStyleSheet* liteModeStyle = nullptr;
    WebKitUserScript* imageOptScript = nullptr;
    WebKitUserScript* avatarScript = nullptr;
    WebKitUserScript* ytQualityScript480 = nullptr;
    WebKitUserScript* ytQualityScript360 = nullptr;
    WebKitUserStyleSheet* adBlockStyle = nullptr;
    WebKitUserScript* ytAdCleanScript = nullptr;
    WebKitUserScript* adBlockScript = nullptr;
    SoupSession* soupSession = nullptr;
    CpuBoostController cpuBoost;
    bool themeDirty = false;

    std::vector<WebTab*> tabs;
    int activeTabIdx = 0;
    int nextTabId = 1;

    char urlBuf[512] = "";
    DeckMode mode = DeckMode::Keyboard;
    LibrarySubTab libSub = LibrarySubTab::Bookmarks;
    SettingsSection settingsSec = SettingsSection::General;
    bool settingsInCategory = false;
    int settingsCatIdx = 0;
    int settingsRowIdx = 0;
    int libRowIdx = 0;
    int menuNavDelta = 0;
    int menuValDelta = 0;
    bool menuActivate = false;
    bool menuBack = false;
    KbLayer kbLayer = KbLayer::Alpha;
    bool shiftOn = false;
    bool typeToPage = false;
    bool editingProfileName = false;
    bool welcomeReturnAfterName = false;
    bool trackpadMode = false;

    // Debug / Experimental options (persisted for RG DS / RG DS+ benchmarking)
    bool dbgForce1Gb = false;
    DebugUaMode dbgUaMode = DebugUaMode::Linux;
    bool dbgDisableServiceWorkers = false;
    bool dbgNoConcurrentJit = false;
    int dbg3GbTightMb = 500;
    int dbgWebkitLimitMb = 0; // 0 = Auto (340MB on 1GB, 1200MB on 3GB)
    int dbgCacheModel = -1;   // -1 = Auto
    int dbgMaxLiveTabs = 0;   // 0 = Auto
    int dbgWebGlMode = 0;     // 0 = Auto
    WebKitUserScript* noSwScript = nullptr;

    // First-run / v0.0.5 Welcome Onboarding
    static constexpr int kWelcomeTargetVer = 5;
    int welcomeVer = 0;
    bool showWelcome = false;
    std::string lastSeenVer;
    bool showWhatsNew = false;
    float whatsNewScrollDelta = 0.0f;
    int welcomeStep = 0; // 0..5
    int welcomeFocusIdx = 0;
    uint32_t welcomeStepStartMs = 0;

    // Virtual cursor (for RG DS+ non-touch top screen via Left Stick + L3, or bottom Trackpad)
    bool cursorVisible = false;
    bool cursorInitialized = false;
    float cursorX = 320.0f;
    float cursorY = 240.0f;
    uint32_t cursorLastMoveMs = 0;
    bool tpActive = false;
    bool tpDragged = false;
    float tpStartX = 0.0f, tpStartY = 0.0f;
    float tpLastX = 0.0f, tpLastY = 0.0f;

    // Settings (persisted — defaults match BananaOS light/green Turntable look if /data/banana/settings.conf uses light)
    Lang lang = Lang::PtBr;
    ThemeMode theme = ThemeMode::Dark;
    int accentIdx = 0;
    bool adaptiveSiteColor = false;
    bool mobileMode = true;
    bool adBlockEnabled = true;
    int defaultZoomPct = 80;
    SearchEngine searchEngine = SearchEngine::DdgLite;
    VideoAspect videoAspect = VideoAspect::Fit;
    VideoQuality videoQuality = VideoQuality::Cap480p;
    bool liteMode = false;
    bool glassButtons = false;
    bool limitImages = true;
    bool useStartPage = true;
    std::string userName;
    std::string userNameBackup;
    std::string avatarUrl;
    std::string avatarSource; // "", "google", "local"

    // Profile Avatar texture
    GLuint avatarTexId = 0;
    std::vector<uint8_t> avatarRgba;
    bool avatarReadyToUpload = false;
    bool avatarFetchInFlight = false;

    // Start Page top-screen touch hit targets
    RectF startSearchRect;
    RectF startGoRect;
    std::vector<std::pair<RectF, std::string>> startCardRects;
    int startFocusIdx = 0; // -1 = Search bar, 0..8 = Bookmark card in 3x3 grid
    float startFocusAnimX = 0.0f;
    float startFocusAnimY = 0.0f;
    uint32_t startFocusChangeMs = 0;
    std::string settingsTopBread;
    std::string settingsTopTitle;
    std::string settingsTopSub;
    std::string settingsTopDesc;
    int settingsTopIconKind = 0; // 0=Browsing,1=Appearance,2=General,3=Privacy,4=Controls,5=Debug,6=About,7=Exit
    GLuint appIconTex = 0;
    std::vector<uint8_t> appIconRgba;
    bool appIconReadyToUpload = false;
    static constexpr int kAppIconSize = 128;

    bool isFullscreen = false;
    bool cinemaMode = false;
    bool swapScreens = false;
    bool l1Held = false;
    bool r1Held = false;
    bool cinemaWakeSwallow = false;
    int bottomAutoOffSec = 0; // 0 = Never, 15, 30, 60
    bool doubleTapWake = false;
    bool showPerfMonitor = false;
    bool spatialNav = false;
    bool trackpadAutoReturn = false;
    bool tpScrollActive = false;
    float tpScrollLastY = 0.0f;
    bool cap30Fps = false;
    uint32_t lastBottomTouchMs = 0;
    uint32_t lastCinemaTapMs = 0;
    uint32_t clearedToastUntil = 0;
    std::string topToastText;
    uint32_t topToastUntil = 0;

    // Pending WebKit media permission request (e.g., microphone for voice messages)
    WebKitPermissionRequest* pendingPermReq = nullptr;
    std::string pendingPermOrigin;

    // Status bar cache (clock + battery + HW info + 1Hz performance monitor)
    std::string clockStr = "00:00";
    BatteryStatus battery;
    PerfStats perf;
    uint32_t lastSysPollMs = 0;
    uint32_t lastPerfPollMs = 0;
    uint32_t lastVolPollMs = 0;
    AlsaVolumeMonitor volMon;
    int volHudPct = -1;
    bool volHudMuted = false;
    uint32_t volHudUntil = 0;
    size_t totalRamMb = 3072;
    std::string glRendererStr = "OpenGL ES 2.0";

    std::vector<Bookmark> bookmarks;
    std::vector<Bookmark> history;
    std::vector<std::shared_ptr<DownloadItem>> downloads;
    std::unordered_map<std::string, FaviconEntry> favicons;

    ImFont* fontRegular = nullptr;
    ImFont* fontBold = nullptr;
    ImFont* fontKeys = nullptr;

    bool running = true;
    bool hasGl = true;
    bool safeMode = false;
    bool useEgl = false;
    bool useDmabufPool = false;
    bool jsEnabled = true;
    PowerMode dbgPowerMode = PowerMode::Auto;
    bool sessionDirty = false;
    bool historyDirty = false;
    uint32_t lastDiskFlushMs = 0;
    uint32_t lastActivityMs = 0;

    // Top-screen touch + kinetic momentum scrolling
    float topStartX = 0.0f;
    float topStartY = 0.0f;
    float topLastX = 0.0f;
    float topLastY = 0.0f;
    bool topDragging = false;
    bool topTouchActive = false;
    uint32_t lastTopTapUpMs = 0;
    float scrollVelX = 0.0f;
    float scrollVelY = 0.0f;
    double pendingScrollDx = 0.0;
    double pendingScrollDy = 0.0;
    int pendingScrollX = -1;
    int pendingScrollY = -1;
    std::string liveDataDir;

    // Independent Dual-Window KMSDRM dirty tracking (top & bottom swap independently with zero cross-panel stall!)
    int bottomDirtyFrames = 4;
    int topDirtyFrames = 4;

    void markBottomDirty(int frames = 3) {
        if (frames > bottomDirtyFrames) bottomDirtyFrames = frames;
    }
    void markTopDirty(int frames = 2) {
        if (frames > topDirtyFrames) topDirtyFrames = frames;
    }

    bool isDarkUi() const { return theme != ThemeMode::Light; }
    bool isProfile1Gb() const {
        static const bool s_envForce1Gb = []() {
            const char* e = std::getenv("BANANA_FORCE_1GB");
            return e && e[0] == '1';
        }();
        return totalRamMb < 1536 || dbgForce1Gb || s_envForce1Gb;
    }

    // Single centralized gatekeeper for all WPE user-interaction dispatches (scroll, pointer, touch, keyboard)
    bool canDispatchWebInput(const WebTab* t) const {
        if (!t || tabs.empty() || showWelcome || showWhatsNew || cinemaMode) return false;
        if (t->state != TabLifecycleState::READY_FIRST_FRAME) return false;
        if (t->is_hibernated || t->intentionalRecycle || t->showStartPage) return false;
        if (!t->webView || !t->wpeBackend || !t->hasValidFrame || t->framesReceived <= 0) return false;
        return true;
    }

    void reloadErrorTab(WebTab* t) {
        if (!t) return;
        t->crashCount = 0;
        t->state = TabLifecycleState::STARTING;
        t->loading = true;
        t->loadFinished = false;
        t->framesReceived = 0;
        if (t->is_hibernated || !t->webView) {
            wakeTab(t);
        } else if (!t->url.empty()) {
            webkit_web_view_load_uri(t->webView, t->url.c_str());
        } else {
            webkit_web_view_reload(t->webView);
        }
        markTopDirty(3);
        markBottomDirty(3);
    }

    bool isTabMobile(const WebTab* t) const {
        if (t && t->uaOverride == BookmarkUaMode::Mobile) return true;
        if (t && t->uaOverride == BookmarkUaMode::Desktop) return false;
        return mobileMode;
    }

static std::string RewriteUrlForMode(const std::string& url, bool wantMobile) {
    auto schemeEnd = url.find("://");
    if (schemeEnd == std::string::npos) return url;
    std::string scheme = url.substr(0, schemeEnd + 3);
    size_t hostStart = schemeEnd + 3;
    size_t pathStart = url.find_first_of("/?#", hostStart);
    std::string host = (pathStart == std::string::npos) ? url.substr(hostStart) : url.substr(hostStart, pathStart - hostStart);
    std::string rest = (pathStart == std::string::npos) ? std::string() : url.substr(pathStart);

    std::string lowHost = host;
    for (char& c : lowHost) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    // Strip YouTube/generic ?app=desktop or ?app=mobile query parameter so mode switches actually stick
    auto stripParam = [&](const std::string& param) {
        size_t pos = 0;
        while ((pos = rest.find(param, pos)) != std::string::npos) {
            if (pos > 0 && (rest[pos - 1] == '?' || rest[pos - 1] == '&')) {
                size_t end = pos + param.size();
                if (end == rest.size() || rest[end] == '&' || rest[end] == '#') {
                    if (rest[pos - 1] == '?' && end < rest.size() && rest[end] == '&') {
                        rest.erase(pos, param.size() + 1);
                    } else {
                        rest.erase(pos - 1, param.size() + 1);
                    }
                    continue;
                }
            }
            pos += param.size();
        }
    };
    stripParam("app=desktop");
    stripParam("app=mobile");

    if (!wantMobile) {
        // Mobile -> Desktop: strip m. / mobile. subdomain generically across sites
        auto mWiki = lowHost.find(".m.wikipedia.org");
        if (mWiki != std::string::npos) {
            host = host.substr(0, mWiki) + ".wikipedia.org";
        } else if (lowHost.rfind("m.", 0) == 0 && lowHost.size() > 2) {
            host = "www." + host.substr(2);
        } else if (lowHost.rfind("mobile.", 0) == 0 && lowHost.size() > 7) {
            host = "www." + host.substr(7);
        }
    } else {
        // Desktop -> Mobile: safely switch known mobile-subdomain hosts (never break /tv, music.youtube.com, or youtu.be)
        bool isTvRoute = (rest.rfind("/tv", 0) == 0);
        if ((lowHost == "www.youtube.com" || lowHost == "youtube.com") && !isTvRoute) {
            host = "m.youtube.com";
        } else if (lowHost == "www.facebook.com" || lowHost == "facebook.com") {
            host = "m.facebook.com";
        } else {
            auto wikiPos = lowHost.find(".wikipedia.org");
            if (wikiPos != std::string::npos && lowHost.find(".m.wikipedia.org") == std::string::npos) {
                host = host.substr(0, wikiPos) + ".m.wikipedia.org";
            }
        }
    }
    return scheme + host + rest;
}

    BookmarkUaMode findBookmarkUaMode(const std::string& url) const {
        if (url.empty()) return BookmarkUaMode::Default;
        for (const auto& b : bookmarks) {
            if (b.url == url && b.uaMode != BookmarkUaMode::Default) return b.uaMode;
        }
        std::string dom = ExtractDomain(url);
        if (!dom.empty()) {
            for (const auto& b : bookmarks) {
                if (b.uaMode != BookmarkUaMode::Default && ExtractDomain(b.url) == dom) return b.uaMode;
            }
        }
        return BookmarkUaMode::Default;
    }

    bool findBookmarkNoJs(const std::string& url) const {
        if (url.empty()) return false;
        for (const auto& b : bookmarks) {
            if (b.url == url) return b.noJs;
        }
        std::string dom = ExtractDomain(url);
        if (!dom.empty()) {
            for (const auto& b : bookmarks) {
                if (b.noJs && ExtractDomain(b.url) == dom) return true;
            }
        }
        return false;
    }

    bool findBookmarkAutoReader(const std::string& url) const {
        if (url.empty()) return false;
        for (const auto& b : bookmarks) {
            if (b.url == url && b.autoReader) return true;
        }
        std::string dom = ExtractDomain(url);
        if (!dom.empty()) {
            for (const auto& b : bookmarks) {
                if (b.autoReader && ExtractDomain(b.url) == dom) return true;
            }
        }
        return false;
    }

    WebTab* currentTab() { return tabs[activeTabIdx]; }

    void syncUrlBuf() {
        std::snprintf(urlBuf, sizeof(urlBuf), "%s", currentTab()->url.c_str());
        markBottomDirty(3);
    }

    void showTopToast(const std::string& msg, uint32_t durationMs = 1700) {
        topToastText = msg;
        topToastUntil = SDL_GetTicks() + durationMs;
        lastActivityMs = SDL_GetTicks();
    }

    void resolvePermissionRequest(bool allow) {
        if (!pendingPermReq) return;
        if (allow) {
            webkit_permission_request_allow(pendingPermReq);
            showTopToast(Tr(lang, "Microfone permitido", "Microphone allowed", "Micrófono permitido", "Микрофон разрешён", "Micro autorisé", "Mikrofon erlaubt"), 1800);
        } else {
            webkit_permission_request_deny(pendingPermReq);
            showTopToast(Tr(lang, "Microfone negado", "Microphone denied", "Micrófono denegado", "Микрофон запрещён", "Micro refusé", "Mikrofon blockiert"), 1800);
        }
        g_object_unref(pendingPermReq);
        pendingPermReq = nullptr;
        pendingPermOrigin.clear();
        markBottomDirty(3);
    }

    void updateTabActivityStates() {
        uint32_t now = SDL_GetTicks();
        for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
            WebTab* t = tabs[i];
            if (i == activeTabIdx) {
                t->lastActiveMs = now;
                if (t->is_hibernated || !t->webView) {
                    wakeTab(t);
                }
                if (t->wpeBackend) {
                    wpe_view_backend_add_activity_state(
                        t->wpeBackend,
                        wpe_view_activity_state_visible |
                        wpe_view_activity_state_in_window |
                        wpe_view_activity_state_focused
                    );
                }
            } else if (!t->is_hibernated && t->wpeBackend) {
                wpe_view_backend_remove_activity_state(
                    t->wpeBackend,
                    wpe_view_activity_state_visible | wpe_view_activity_state_focused
                );
            }
        }
    }

    void detachTabFramesBeforeProcessReset(WebTab* t, bool processStillAlive) {
        if (!t) return;
        if (hasGl && t->texId && useEgl) {
            GLenum fmt = g_hasBgraExt ? GL_BGRA_EXT : GL_RGBA;
            uint32_t zeroPx = 0xFF000000u;
            glBindTexture(GL_TEXTURE_2D, t->texId);
            glTexImage2D(GL_TEXTURE_2D, 0, fmt, 1, 1, 0, fmt, GL_UNSIGNED_BYTE, &zeroPx);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        struct wpe_dmabuf_pool_entry* p1 = nullptr;
        struct wpe_dmabuf_pool_entry* p2 = nullptr;
        struct wpe_dmabuf_pool_entry* p3 = nullptr;
        struct wpe_view_backend_dmabuf_pool_fdo* pool = nullptr;
        uint64_t releaseGen = 0;
        {
            std::lock_guard<std::mutex> lk(g_dmabufMtx);
            pool = t->dmabufPool;
            releaseGen = t->generation;
            t->generation++;
            t->blockOldProcessCommits = true;
            p1 = t->pendingDmabufEntry; t->pendingDmabufEntry = nullptr;
            p2 = t->retiredDmabufEntry; t->retiredDmabufEntry = nullptr;
            p3 = t->currentDmabufEntry; t->currentDmabufEntry = nullptr;
            t->eglImgDirty = false;
            t->hasValidFrame = false;
            t->needsFrameComplete = false;
        }
        if (processStillAlive && pool) {
            if (p1) SafeReleaseDmabufEntry(pool, p1, releaseGen);
            if (p2) SafeReleaseDmabufEntry(pool, p2, releaseGen);
            if (p3) SafeReleaseDmabufEntry(pool, p3, releaseGen);
        }
        if (t->pendingEglImg) {
            if (processStillAlive && t->exportable) {
                wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(t->exportable, t->pendingEglImg);
            }
            t->pendingEglImg = nullptr;
        }
        if (t->retiredEglImg) {
            if (processStillAlive && t->exportable) {
                wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(t->exportable, t->retiredEglImg);
            }
            t->retiredEglImg = nullptr;
        }
        if (t->currentEglImg) {
            if (processStillAlive && t->exportable) {
                wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(t->exportable, t->currentEglImg);
            }
            t->currentEglImg = nullptr;
        }
    }

    void teardownTabView(WebTab* t) {
        if (!t || !t->webView) return;
        t->is_hibernated = true;
        t->state = TabLifecycleState::HIBERNATED;
        t->loading = false;
        t->zoomDirty = false;

        WebKitWebView* view = t->webView;
        g_signal_handlers_disconnect_by_data(view, this);
        webkit_web_view_stop_loading(view);

        // Detach texId and release active DMA-BUF pool entries BEFORE terminating the WebProcess
        if (hasGl && t->texId && useEgl) {
            GLenum fmt = g_hasBgraExt ? GL_BGRA_EXT : GL_RGBA;
            uint32_t zeroPx = 0xFF000000u;
            glBindTexture(GL_TEXTURE_2D, t->texId);
            glTexImage2D(GL_TEXTURE_2D, 0, fmt, 1, 1, 0, fmt, GL_UNSIGNED_BYTE, &zeroPx);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        {
            struct wpe_dmabuf_pool_entry* p1 = nullptr;
            struct wpe_dmabuf_pool_entry* p2 = nullptr;
            struct wpe_dmabuf_pool_entry* p3 = nullptr;
            struct wpe_view_backend_dmabuf_pool_fdo* pool = nullptr;
            uint64_t releaseGen = 0;
            {
                std::lock_guard<std::mutex> lk(g_dmabufMtx);
                pool = t->dmabufPool;
                t->dmabufPool = nullptr;
                releaseGen = t->generation;
                t->generation++;
                p1 = t->pendingDmabufEntry; t->pendingDmabufEntry = nullptr;
                p2 = t->retiredDmabufEntry; t->retiredDmabufEntry = nullptr;
                p3 = t->currentDmabufEntry; t->currentDmabufEntry = nullptr;
                t->hasValidFrame = false;
            }
            if (pool) {
                if (p1) SafeReleaseDmabufEntry(pool, p1, releaseGen);
                if (p2) SafeReleaseDmabufEntry(pool, p2, releaseGen);
                if (p3) SafeReleaseDmabufEntry(pool, p3, releaseGen);
            }
        }

        webkit_web_view_terminate_web_process(view);

        if (t->pendingEglImg && t->exportable) {
            wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(t->exportable, t->pendingEglImg);
            t->pendingEglImg = nullptr;
        }
        if (t->retiredEglImg && t->exportable) {
            wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(t->exportable, t->retiredEglImg);
            t->retiredEglImg = nullptr;
        }
        if (t->currentEglImg && t->exportable) {
            wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(t->exportable, t->currentEglImg);
            t->currentEglImg = nullptr;
        }
        t->webView = nullptr;
        t->wpeBackend = nullptr;
        t->exportable = nullptr;
        t->eglImgDirty = false;
        t->texDirty = false;
        t->hasValidFrame = false;
        t->needsFrameComplete = false;
        g_object_unref(view);
    }

    void hibernateTab(WebTab* t) {
        if (!t || t->is_hibernated || !t->webView) return;
        teardownTabView(t);
        malloc_trim(0);
        std::fprintf(stderr, "[mem] Hibernated inactive tab #%d (%s)\n", t->id, t->url.c_str());
        LogMemoryTelemetry("HibernateTab", t->url);
    }

    void hibernateInactiveTabs(bool immediate = false) {
        const bool lowRam = isProfile1Gb();
        const bool memTight = !lowRam && (GetMemAvailableMb() < static_cast<size_t>(dbg3GbTightMb));
        int maxActive = (dbgMaxLiveTabs > 0) ? dbgMaxLiveTabs : ((lowRam || memTight) ? 1 : 2);
        uint32_t now = SDL_GetTicks();
        // Count live non-hibernated tabs
        std::vector<WebTab*> bgLive;
        for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
            if (i == activeTabIdx) continue;
            if (tabs[i]->webView && !tabs[i]->is_hibernated) {
                bgLive.push_back(tabs[i]);
            }
        }
        if (static_cast<int>(bgLive.size()) + 1 <= maxActive) return;
        std::sort(bgLive.begin(), bgLive.end(), [](const WebTab* a, const WebTab* b) {
            return a->lastActiveMs < b->lastActiveMs;
        });
        int toHibernate = static_cast<int>(bgLive.size()) + 1 - maxActive;
        uint32_t graceMs = (immediate || memTight) ? 0u : 15000u;
        for (int i = 0; i < toHibernate; ++i) {
            if (immediate || memTight || (now - bgLive[i]->lastActiveMs >= graceMs)) {
                hibernateTab(bgLive[i]);
            }
        }
    }

    void setCinemaMode(bool on) {
        if (cinemaMode == on) return;
        cinemaMode = on;
        SetUiBacklightPower(!on, swapScreens);
        uint32_t now = SDL_GetTicks();
        lastActivityMs = now;
        lastCinemaTapMs = 0;
        if (!on) {
            lastBottomTouchMs = now;
            markBottomDirty(3);
        }
    }

    void applyWebContextLang() {
        if (!webContext) return;
        const char* langsPt[] = {"pt-BR", "pt", "en-US", nullptr};
        const char* langsEn[] = {"en-US", "en", nullptr};
        const char* langsEs[] = {"es-ES", "es", "en-US", nullptr};
        const char* langsRu[] = {"ru-RU", "ru", "en-US", nullptr};
        const char* langsFr[] = {"fr-FR", "fr", "en-US", nullptr};
        const char* langsDe[] = {"de-DE", "de", "en-US", nullptr};
        const char* const* chosen = langsEn;
        if (lang == Lang::PtBr) chosen = langsPt;
        else if (lang == Lang::Es) chosen = langsEs;
        else if (lang == Lang::Ru) chosen = langsRu;
        else if (lang == Lang::Fr) chosen = langsFr;
        else if (lang == Lang::De) chosen = langsDe;
        webkit_web_context_set_preferred_languages(webContext, chosen);
    }

    void applyVideoAspectToView(WebKitWebView* view) {
        if (!view) return;
        char js[256];
        std::snprintf(
            js, sizeof(js),
            "window.__bananaAspectMode='%s';if(window.__bananaSetAspect)window.__bananaSetAspect('%s');",
            VideoAspectCssKey(videoAspect), VideoAspectCssKey(videoAspect)
        );
        EvalJs(view, js);
    }

    void resetFullscreenOnContextSwitch() {
        if (isFullscreen) {
            if (!tabs.empty() && currentTab()->webView) {
                EvalJs(currentTab()->webView, "if(window.__bananaExitFs)window.__bananaExitFs();else{try{document.exitFullscreen();}catch(e){}try{document.webkitExitFullscreen();}catch(e){}}");
            }
            isFullscreen = false;
            markBottomDirty(2);
        }
    }

    void pauseMediaInTab(WebTab* t) {
        if (t && t->webView && !t->is_hibernated) {
            EvalJs(t->webView, "document.querySelectorAll('video,audio').forEach(function(m){try{if(!m.paused)m.pause();}catch(e){}});");
        }
    }

    void switchTabTo(int newIdx) {
        if (tabs.empty()) return;
        int n = static_cast<int>(tabs.size());
        int wrapped = ((newIdx % n) + n) % n;
        if (wrapped == activeTabIdx) return;
        WebTab* prevTab = currentTab();
        pauseMediaInTab(prevTab);
        resetFullscreenOnContextSwitch();
        activeTabIdx = wrapped;
        editingProfileName = false;
        if (isProfile1Gb() && prevTab && !prevTab->is_hibernated) {
            hibernateTab(prevTab);
        }
        syncUrlBuf();
        updateTabActivityStates();
        hibernateInactiveTabs(isProfile1Gb());
        saveSession();
    }

    void exitFullscreenNow() {
        if (tabs.empty() || !currentTab()->webView) return;
        WebTab* t = currentTab();
        EvalJs(t->webView, "if(window.__bananaExitFs)window.__bananaExitFs();else{try{document.exitFullscreen();}catch(e){}try{document.webkitExitFullscreen();}catch(e){}}");
        isFullscreen = false;
        markBottomDirty(2);
    }

    void toggleFullscreenNow() {
        if (tabs.empty() || !currentTab()->webView) return;
        if (isFullscreen) {
            exitFullscreenNow();
            return;
        }
        isFullscreen = true;
        markBottomDirty(2);
        EvalJs(currentTab()->webView,
            "if(window.__bananaToggleFs){window.__bananaToggleFs();}"
            "else{var el=document.querySelector('#player-container-id,#movie_player,.html5-video-player,video');"
            "if(el&&el.requestFullscreen)el.requestFullscreen();}"
        );
    }

    void applyVideoAspectToAllTabs() {
        for (WebTab* t : tabs) {
            if (!t->is_hibernated && t->webView) {
                applyVideoAspectToView(t->webView);
            }
        }
    }

    void cycleVideoAspect() {
        static uint32_t lastAspectCycleMs = 0;
        uint32_t now = SDL_GetTicks();
        if (now - lastAspectCycleMs < 240) return;
        lastAspectCycleMs = now;
        int next = (static_cast<int>(videoAspect) + 1) % 4;
        videoAspect = static_cast<VideoAspect>(next);
        saveSettings();
        applyVideoAspectToAllTabs();
        std::string prefix = Tr(lang, "Proporção: ", "Aspect: ", "Proporción: ", "Формат: ", "Format : ", "Format: ");
        showTopToast(prefix + VideoAspectLabel(videoAspect, lang));
    }

    void applySettingsToTab(WebTab* t) {
        if (!t || t->is_hibernated || !t->webView) return;
        const bool lowRam = isProfile1Gb();
        WebKitSettings* ws = webkit_web_view_get_settings(t->webView);
        webkit_settings_set_user_agent(ws, SelectUserAgentForUrl(isTabMobile(t), t->url, dbgUaMode));
        webkit_settings_set_enable_javascript(ws, (jsEnabled && !t->jsDisabled) ? TRUE : FALSE);
        webkit_settings_set_enable_mediasource(ws, TRUE);
        webkit_settings_set_enable_webaudio(ws, TRUE);
        bool wantWebGl = (dbgWebGlMode == 2) ? true : ((dbgWebGlMode == 1) ? false : !lowRam);
        webkit_settings_set_enable_webgl(ws, wantWebGl ? TRUE : FALSE);
        webkit_settings_set_enable_media(ws, TRUE);
        webkit_settings_set_enable_media_capabilities(ws, TRUE);
        webkit_settings_set_enable_media_stream(ws, TRUE);
        webkit_settings_set_enable_fullscreen(ws, TRUE);
        webkit_settings_set_media_playback_requires_user_gesture(ws, FALSE);
        webkit_settings_set_media_playback_allows_inline(ws, TRUE);
        webkit_settings_set_enable_page_cache(ws, FALSE);
        webkit_settings_set_enable_smooth_scrolling(ws, FALSE);
        webkit_settings_set_enable_spatial_navigation(ws, spatialNav ? TRUE : FALSE);
        webkit_settings_set_enable_write_console_messages_to_stdout(ws, hasGl ? FALSE : TRUE);
        webkit_web_view_set_zoom_level(t->webView, t->zoomPct / 100.0);
        applyVideoAspectToView(t->webView);
    }

    void applyAdBlockState() {
        if (!contentManager) return;
        const bool lowRam = isProfile1Gb();
        webkit_user_content_manager_remove_all_filters(contentManager);
        webkit_user_content_manager_remove_all_style_sheets(contentManager);
        webkit_user_content_manager_remove_all_scripts(contentManager);

        // Always keep Fullscreen/Aspect UX helpers + global animation/transition reducer + Google Avatar sync
        if (baseUxStyle) webkit_user_content_manager_add_style_sheet(contentManager, baseUxStyle);
        if (globalPerfStyle) webkit_user_content_manager_add_style_sheet(contentManager, globalPerfStyle);
        if (baseUxScript) webkit_user_content_manager_add_script(contentManager, baseUxScript);
        if (avatarScript) webkit_user_content_manager_add_script(contentManager, avatarScript);

        // Optional Lite Mode CSS (forced ON in 1 GB RG DS+ mode to save GPU/RAM)
        if ((liteMode || lowRam) && liteModeStyle) {
            webkit_user_content_manager_add_style_sheet(contentManager, liteModeStyle);
        }

        // Optional 4K Image Resolution Limiter (<= 400px, forced ON in 1 GB RG DS+ mode)
        if ((limitImages || lowRam) && imageOptScript) {
            webkit_user_content_manager_add_script(contentManager, imageOptScript);
        }

        // YouTube H.264 30fps quality cap (forced 360p in 1 GB RG DS+ mode)
        if (lowRam && ytQualityScript360) {
            webkit_user_content_manager_add_script(contentManager, ytQualityScript360);
        } else if (videoQuality == VideoQuality::Cap480p && ytQualityScript480) {
            webkit_user_content_manager_add_script(contentManager, ytQualityScript480);
        } else if (videoQuality == VideoQuality::Cap360p && ytQualityScript360) {
            webkit_user_content_manager_add_script(contentManager, ytQualityScript360);
        }

        if (adBlockEnabled) {
            if (adBlockFilter) webkit_user_content_manager_add_filter(contentManager, adBlockFilter);
            if (adBlockStyle) webkit_user_content_manager_add_style_sheet(contentManager, adBlockStyle);
            if (ytAdCleanScript) webkit_user_content_manager_add_script(contentManager, ytAdCleanScript);
            if (adBlockScript) webkit_user_content_manager_add_script(contentManager, adBlockScript);
        }
        if (lowRam && lowRamFilter) {
            webkit_user_content_manager_add_filter(contentManager, lowRamFilter);
        }
        if (lowRam && lowRamMediaScript) {
            webkit_user_content_manager_add_script(contentManager, lowRamMediaScript);
        }
        if (dbgDisableServiceWorkers) {
            if (!noSwScript) {
                static const char* kNoSwJs = R"JS(
try {
  if ('serviceWorker' in navigator) {
    Object.defineProperty(navigator, 'serviceWorker', { get: function() { return undefined; } });
  }
} catch(e) {}
)JS";
                noSwScript = webkit_user_script_new(kNoSwJs, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
                                                    WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, nullptr, nullptr);
            }
            if (noSwScript) webkit_user_content_manager_add_script(contentManager, noSwScript);
        }
    }

    WebKitMemoryPressureSettings* createMemoryPressureSettings() const {
        const bool lowRam = isProfile1Gb();
        WebKitMemoryPressureSettings* mps = webkit_memory_pressure_settings_new();
        unsigned int limitMb = (dbgWebkitLimitMb > 0) ? static_cast<unsigned int>(dbgWebkitLimitMb)
                                                    : (lowRam ? 460u : 1200u);
        webkit_memory_pressure_settings_set_memory_limit(mps, limitMb);
        // NOTE: strict_threshold MUST be set before conservative_threshold (default strict is 0.50!)
        webkit_memory_pressure_settings_set_strict_threshold(mps, lowRam ? 0.80 : 0.85);
        webkit_memory_pressure_settings_set_conservative_threshold(mps, lowRam ? 0.60 : 0.65);
        webkit_memory_pressure_settings_set_kill_threshold(mps, 0.0);
        webkit_memory_pressure_settings_set_poll_interval(mps, lowRam ? 2.0 : 4.0);
        return mps;
    }

    void applyCacheModel() const {
        if (!webContext) return;
        const bool lowRam = isProfile1Gb();
        WebKitCacheModel cm = lowRam ? WEBKIT_CACHE_MODEL_DOCUMENT_BROWSER : WEBKIT_CACHE_MODEL_WEB_BROWSER;
        if (dbgCacheModel == 0) cm = WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER;
        else if (dbgCacheModel == 1) cm = WEBKIT_CACHE_MODEL_DOCUMENT_BROWSER;
        else if (dbgCacheModel == 2) cm = WEBKIT_CACHE_MODEL_WEB_BROWSER;
        webkit_web_context_set_cache_model(webContext, cm);
    }

    void configureWebKitMemoryPressure() {
        const bool lowRam = isProfile1Gb();
        setenv("NO_AT_BRIDGE", "1", 1);
        setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/dev/null", 1);
        setenv("WEBKIT_SKIA_MSAA_SAMPLE_COUNT", "0", 1);
        if (!useEgl) {
            setenv("WEBKIT_SKIA_GPU_PAINTING_THREADS", "0", 1);
        } else {
            unsetenv("WEBKIT_SKIA_GPU_PAINTING_THREADS");
        }
        unsetenv("MESA_SHADER_CACHE_DISABLE");
        unsetenv("MESA_GLSL_CACHE_DISABLE");
        unsetenv("G_SLICE");
        unsetenv("Malloc");
        unsetenv("JSC_useJIT");
        unsetenv("JSC_useDFGJIT");
        unsetenv("JSC_forceRAMSize");
        unsetenv("JSC_ramSize");
        unsetenv("WEBKIT_DISABLE_DMABUF_RENDERER");
        if (lowRam) {
            // Profile 1GB (RG DS+ without swap): MALLOC_ARENA_MAX=2, JSC_useFTLJIT=0, Skia=2 so video doesn't stall
            setenv("BANANA_LOW_RAM", "1", 1);
            setenv("MALLOC_ARENA_MAX", "2", 1);
            setenv("JSC_useFTLJIT", "0", 1);
            setenv("JSC_numberOfDFGCompilerThreads", "1", 1);
            setenv("JSC_numberOfFTLCompilerThreads", "0", 1);
            setenv("WEBKIT_SKIA_CPU_PAINTING_THREADS", "2", 1);
        } else {
            // Profile 3GB (RG DS): MALLOC_ARENA_MAX=4, full multi-core DFG+FTL JIT enabled
            unsetenv("BANANA_LOW_RAM");
            setenv("MALLOC_ARENA_MAX", "4", 1);
            unsetenv("JSC_useFTLJIT");
            setenv("JSC_numberOfDFGCompilerThreads", "2", 1);
            setenv("JSC_numberOfFTLCompilerThreads", "2", 1);
            setenv("WEBKIT_SKIA_CPU_PAINTING_THREADS", "3", 1);
        }
        if (dbgNoConcurrentJit) {
            setenv("JSC_useConcurrentJIT", "0", 1);
        } else {
            unsetenv("JSC_useConcurrentJIT");
        }
        if (networkSession) {
            WebKitMemoryPressureSettings* mps = createMemoryPressureSettings();
            webkit_network_session_set_memory_pressure_settings(mps);
            webkit_memory_pressure_settings_free(mps);
        }
        applyCacheModel();
        unsigned int effectiveLimitMb = (dbgWebkitLimitMb > 0) ? static_cast<unsigned int>(dbgWebkitLimitMb)
                                                               : (lowRam ? 460u : 1200u);
        std::fprintf(stderr, "[mem] Auto-Profile=%s (MemTotal=%zuMB) -> WebKit limit=%uMB (poll=%.1fs)\n",
                     lowRam ? "1GB-RGDS+" : "3GB-RGDS", totalRamMb, effectiveLimitMb, lowRam ? 2.0 : 4.0);
        std::fflush(stderr);
    }

    void applySettingsToAllTabs(bool reloadActive) {
        applyWebContextLang();
        for (WebTab* t : tabs) {
            if (!t->is_hibernated && t->webView) applySettingsToTab(t);
        }
        if (reloadActive && !tabs.empty() && currentTab()->webView && !currentTab()->is_hibernated) {
            webkit_web_view_reload(currentTab()->webView);
        }
    }

    void runPageJs(const char* js) {
        if (tabs.empty() || !currentTab()->webView) return;
        EvalJs(currentTab()->webView, js);
    }

    static std::string EscapeHtmlText(const std::string& s) {
        std::string out;
        out.reserve(s.size() + 16);
        for (char c : s) {
            if (c == '&') out += "&amp;";
            else if (c == '<') out += "&lt;";
            else if (c == '>') out += "&gt;";
            else if (c == '"') out += "&quot;";
            else out.push_back(c);
        }
        return out;
    }

    static std::string BuildReaderHtml(const std::string& title, const std::string& domain,
                                       const std::string& bodyHtml, bool dark) {
        const char* bg   = dark ? "#141419" : "#f7f8fa";
        const char* fg   = dark ? "#eae8e1" : "#1c1f24";
        const char* mut  = dark ? "#9c988c" : "#5e6772";
        const char* lnk  = dark ? "#7ab8ff" : "#1b63c6";
        const char* qbg  = dark ? "#1f1e27" : "#ebeff4";
        const char* brd  = dark ? "#32303e" : "#d0d7e0";
        std::string html;
        html.reserve(bodyHtml.size() + 1600);
        html += "<!DOCTYPE html><html><head><meta charset='utf-8'>";
        html += "<meta http-equiv='Content-Security-Policy' content=\"default-src 'none'; img-src http: https: data:; style-src 'unsafe-inline';\">";
        html += "<meta name='viewport' content='width=device-width,initial-scale=1'>";
        html += "<title>";
        html += EscapeHtmlText(title);
        html += "</title><style>";
        html += "html,body{margin:0;padding:0;background:"; html += bg; html += ";color:"; html += fg;
        html += ";font-family:DejaVu Sans,sans-serif;font-size:18px;line-height:1.58;word-wrap:break-word;}";
        html += "main{max-width:600px;margin:0 auto;padding:18px 18px 42px;}";
        html += "header{border-bottom:1px solid "; html += brd; html += ";padding-bottom:12px;margin-bottom:16px;}";
        html += "h1{font-size:23px;line-height:1.25;margin:0 0 6px;}";
        html += ".meta{font-size:13px;color:"; html += mut; html += ";}";
        html += "h2{font-size:20px;margin:22px 0 8px;}h3,h4{font-size:18px;margin:18px 0 6px;}";
        html += "p{margin:0 0 14px;}a{color:"; html += lnk; html += ";}";
        html += "ul,ol{padding-left:22px;margin:0 0 14px;}li{margin-bottom:6px;}";
        html += "blockquote{margin:14px 0;padding:10px 14px;background:"; html += qbg;
        html += ";border-left:3px solid "; html += lnk; html += ";border-radius:4px;}";
        html += "pre,code{background:"; html += qbg; html += ";border-radius:4px;font-size:15px;}";
        html += "pre{padding:10px;overflow-x:auto;}";
        html += "img{max-width:100%;height:auto;display:block;margin:12px auto;border-radius:6px;}";
        html += "figure{margin:14px 0;}figcaption{font-size:13px;color:"; html += mut; html += ";text-align:center;}";
        html += "</style></head><body><main><header><h1>";
        html += EscapeHtmlText(title);
        html += "</h1><div class='meta'>";
        html += EscapeHtmlText(domain);
        html += "</div></header><article>";
        html += bodyHtml;
        html += "</article></main></body></html>";
        return html;
    }

    void activateReaderMode(WebTab* t, bool silent = false) {
        if (!t || t->is_hibernated || !t->webView || t->readerModeActive) return;
        if (t->showStartPage || t->url.empty()) {
            if (!silent) {
                showTopToast(Tr(lang, "Abra um artigo primeiro", "Open an article first", "Abre un artículo primero",
                                "Сначала откройте статью", "Ouvrez un article d'abord", "Zuerst Artikel öffnen"), 1800);
            }
            return;
        }
        struct ReaderReq {
            AppState* app;
            bool silent;
        };
        static const char* kReaderExtractJs = R"JS(
(function() {
  try {
    var host = (location.hostname || '').toLowerCase();
    var blocked = [
      'youtube.com', 'youtu.be', 'discord.com', 'discordapp.com',
      'telegram.org', 'tiktok.com', 'twitch.tv', 'instagram.com',
      'x.com', 'twitter.com', 'spotify.com', 'whatsapp.com', 'netflix.com'
    ];
    for (var b = 0; b < blocked.length; b++) {
      if (host === blocked[b] || host.slice(-(blocked[b].length + 1)) === '.' + blocked[b]) return '';
    }
    function pickRoot() {
      var direct = document.querySelector('article, #mw-content-text, [role="main"] article, main, [role="main"]');
      if (direct && (direct.innerText || '').trim().length >= 260) return direct;
      var best = null, bestScore = 0;
      var cands = document.querySelectorAll('article, main, section, div');
      for (var i = 0; i < cands.length && i < 160; i++) {
        var el = cands[i];
        var ps = el.querySelectorAll(':scope > p');
        if (ps.length < 2) continue;
        var score = 0;
        for (var j = 0; j < ps.length; j++) score += (ps[j].innerText || '').trim().length;
        if (score > bestScore) { bestScore = score; best = el; }
      }
      return bestScore >= 260 ? best : null;
    }
    var root = pickRoot();
    if (!root) return '';
    var titleEl = document.querySelector('article h1, main h1, h1');
    var title = (titleEl && titleEl.innerText ? titleEl.innerText : (document.title || location.hostname)).trim();
    var out = [];
    var totalChars = 0;
    var pCount = 0;
    var pChars = 0;
    var nodes = root.querySelectorAll('h2, h3, h4, p, ul, ol, blockquote, pre, figure, img');
    var seen = new Set();
    for (var i = 0; i < nodes.length && out.length < 260; i++) {
      var n = nodes[i];
      if (n.closest && n.closest('nav, aside, footer, form, header, script, style, .navbox, .sidebar, .comments, #comments')) continue;
      if (n.parentElement && seen.has(n.parentElement)) continue;
      var tag = n.tagName.toLowerCase();
      if (tag === 'img') {
        if (n.closest && n.closest('figure')) continue;
        var src = n.currentSrc || n.src || '';
        if (!src || src.indexOf('http') !== 0) continue;
        var w = n.naturalWidth || n.width || 0;
        var h = n.naturalHeight || n.height || 0;
        if (w > 0 && w < 90 && h > 0 && h < 90) continue;
        out.push('<img src="' + src.replace(/"/g, '&quot;') + '">');
        continue;
      }
      if (tag === 'figure') {
        var fi = n.querySelector('img');
        if (fi) {
          var fsrc = fi.currentSrc || fi.src || '';
          if (fsrc && fsrc.indexOf('http') === 0) {
            var cap = n.querySelector('figcaption');
            var ctxt = cap ? (cap.innerText || '').trim().replace(/</g, '&lt;') : '';
            out.push('<figure><img src="' + fsrc.replace(/"/g, '&quot;') + '">' + (ctxt ? '<figcaption>' + ctxt + '</figcaption>' : '') + '</figure>');
          }
        }
        seen.add(n);
        continue;
      }
      var txt = (n.innerText || '').trim();
      if (txt.length < (tag === 'p' ? 28 : 3)) continue;
      seen.add(n);
      totalChars += txt.length;
      if (tag === 'p') { pCount++; pChars += txt.length; }
      if (tag === 'ul' || tag === 'ol') {
        var lis = n.querySelectorAll('li');
        var lhtml = '';
        for (var k = 0; k < lis.length && k < 40; k++) {
          var lt = (lis[k].innerText || '').trim().replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');
          if (lt) lhtml += '<li>' + lt + '</li>';
        }
        if (lhtml) out.push('<' + tag + '>' + lhtml + '</' + tag + '>');
      } else {
        var esc = txt.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');
        out.push('<' + tag + '>' + esc + '</' + tag + '>');
      }
    }
    if (totalChars < 280 || (pCount < 2 && pChars < 220) || out.length === 0) return '';
    return title.replace(/\r?\n/g, ' ') + '\n' + out.join('');
  } catch (e) {
    return '';
  }
})();
)JS";
        auto* req = new ReaderReq{this, silent};
        webkit_web_view_evaluate_javascript(
            t->webView, kReaderExtractJs, -1, nullptr, nullptr, nullptr,
            +[](GObject* src, GAsyncResult* res, gpointer ud) {
                auto* req = static_cast<ReaderReq*>(ud);
                AppState* a = req->app;
                bool isSilent = req->silent;
                delete req;

                auto* view = WEBKIT_WEB_VIEW(src);
                GError* err = nullptr;
                JSCValue* val = webkit_web_view_evaluate_javascript_finish(view, res, &err);
                std::string payload;
                if (val && jsc_value_is_string(val)) {
                    gchar* s = jsc_value_to_string(val);
                    if (s) { payload = s; g_free(s); }
                }
                if (val) g_object_unref(val);
                if (err) g_error_free(err);

                WebTab* tab = nullptr;
                for (WebTab* cand : a->tabs) {
                    if (cand->webView == view && !cand->is_hibernated) { tab = cand; break; }
                }
                if (!tab) return;

                auto nl = payload.find('\n');
                if (payload.empty() || nl == std::string::npos || nl + 1 >= payload.size()) {
                    if (!isSilent) {
                        a->showTopToast(Tr(a->lang,
                            "Esta página não é um artigo",
                            "No readable article found",
                            "Esta página no es un artículo",
                            "Статья не найдена",
                            "Aucun article détecté",
                            "Kein Artikel gefunden"), 2200);
                    }
                    return;
                }
                std::string artTitle = payload.substr(0, nl);
                std::string bodyHtml = payload.substr(nl + 1);
                std::string origUrl = tab->url;
                std::string fullHtml = BuildReaderHtml(artTitle, ExtractDomain(origUrl), bodyHtml, a->isDarkUi());

                // Recycle WPEWebProcess so heavy JS/DOM memory from the original page is actually freed!
                a->hibernateTab(tab);
                tab->url.clear();
                a->wakeTab(tab);
                tab->url = origUrl;
                tab->readerOrigUrl = origUrl;
                tab->readerModeActive = true;
                tab->pendingAutoReader = false;
                if (!artTitle.empty()) tab->title = artTitle;
                if (tab->webView) {
                    webkit_web_view_load_html(tab->webView, fullHtml.c_str(), origUrl.c_str());
                }
                a->markBottomDirty(3);
                std::fprintf(stderr, "[reader] Static Reader Mode ON (recycled WPE) for %s (%zu bytes)\n",
                             origUrl.c_str(), fullHtml.size());
                LogMemoryTelemetry("ReaderModeOn", origUrl);
            },
            req
        );
    }

    void toggleReaderMode() {
        if (tabs.empty()) return;
        WebTab* t = currentTab();
        if (!t || t->is_hibernated || !t->webView) return;
        if (t->readerModeActive) {
            std::string orig = t->readerOrigUrl;
            t->readerModeActive = false;
            t->pendingAutoReader = false;
            t->readerOrigUrl.clear();
            if (!orig.empty()) {
                webkit_web_view_load_uri(t->webView, orig.c_str());
            }
            markBottomDirty(3);
            return;
        }
        activateReaderMode(t, false);
    }

    void loadSettings() {
        fs::create_directories(dataDir);
        fs::create_directories(favDir);
        // Default for new users: Dark theme + Banana Yellow accent (0)
        theme = ThemeMode::Dark;
        accentIdx = 0;
        std::ifstream f(dataDir + "/settings.ini");
        std::string line;
        bool hasThemeKey = false;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq);
            std::string v = line.substr(eq + 1);
            if (k == "lang") {
                if (v == "en") lang = Lang::En;
                else if (v == "es") lang = Lang::Es;
                else if (v == "ru") lang = Lang::Ru;
                else if (v == "fr") lang = Lang::Fr;
                else if (v == "de") lang = Lang::De;
                else lang = Lang::PtBr;
                kbLayer = (lang == Lang::Ru) ? KbLayer::Cyrillic : KbLayer::Alpha;
            }
            else if (k == "theme") {
                hasThemeKey = true;
                int tv = std::atoi(v.c_str());
                // Support both 0=Dark, 1=Light and legacy 0=ZenDark, 2=ZenLight
                if (tv == 1 || tv == 2) theme = ThemeMode::Light;
                else if (tv == 0) theme = ThemeMode::Dark;
                else hasThemeKey = false;
            } else if (k == "dark" && !hasThemeKey) {
                theme = (v == "0") ? ThemeMode::Light : ThemeMode::Dark;
            } else if (k == "accent") {
                accentIdx = std::clamp(std::atoi(v.c_str()), 0, kAccentCount - 1);
            } else if (k == "adaptive_color") {
                adaptiveSiteColor = (v == "1");
            } else if (k == "mobile") mobileMode = (v != "0");
            else if (k == "adblock") adBlockEnabled = (v != "0");
            else if (k == "zoom") defaultZoomPct = std::clamp(std::atoi(v.c_str()), 60, 180);
            else if (k == "search") {
                searchEngine = static_cast<SearchEngine>(std::clamp(std::atoi(v.c_str()), 0, 3));
            } else if (k == "aspect") {
                videoAspect = static_cast<VideoAspect>(std::clamp(std::atoi(v.c_str()), 0, 3));
            } else if (k == "vqual") {
                videoQuality = static_cast<VideoQuality>(std::clamp(std::atoi(v.c_str()), 0, 2));
            } else if (k == "lite") {
                liteMode = (v != "0");
            } else if (k == "glass") {
                glassButtons = (v == "1");
            } else if (k == "imgopt") {
                limitImages = (v != "0");
            } else if (k == "startpage") {
                useStartPage = (v != "0");
            } else if (k == "username") {
                userName = v;
            } else if (k == "avatar_url") {
                avatarUrl = v;
            } else if (k == "bottom_off") {
                int s = std::atoi(v.c_str());
                bottomAutoOffSec = (s == 15 || s == 30 || s == 60) ? s : 0;
            } else if (k == "dtap_wake") {
                doubleTapWake = (v == "1");
            } else if (k == "perfmon") {
                showPerfMonitor = (v != "0");
            } else if (k == "spatial_nav") {
                spatialNav = (v == "1");
            } else if (k == "fps30") {
                cap30Fps = (v == "1");
            } else if (k == "js") {
                jsEnabled = (v != "0");
            } else if (k == "dbg_power") {
                dbgPowerMode = static_cast<PowerMode>(std::clamp(std::atoi(v.c_str()), 0, 2));
            } else if (k == "welcome_ver") {
                welcomeVer = std::atoi(v.c_str());
            } else if (k == "last_seen_ver") {
                lastSeenVer = v;
            } else if (k == "dbg_force_1gb") {
                dbgForce1Gb = (v == "1");
            } else if (k == "dbg_ua") {
                dbgUaMode = static_cast<DebugUaMode>(std::clamp(std::atoi(v.c_str()), 0, 3));
            }
            // Note: legacy risky debug flags (dbg_no_sw, dbg_no_cjit, dbg_wk_limit, dbg_cache_model, dbg_max_tabs, dbg_webgl)
            // are intentionally reset to safe Auto defaults.
        }
        showWelcome = (welcomeVer < kWelcomeTargetVer);
        showWhatsNew = (!showWelcome && lastSeenVer != kAppVersion);
        if (showWelcome) {
            welcomeStep = 0;
            welcomeStepStartMs = SDL_GetTicks();
        }
    }

    void saveSettings() {
        fs::create_directories(dataDir);
        std::ofstream f(dataDir + "/settings.ini", std::ios::trunc);
        const char* langCode = "pt";
        if (lang == Lang::En) langCode = "en";
        else if (lang == Lang::Es) langCode = "es";
        else if (lang == Lang::Ru) langCode = "ru";
        else if (lang == Lang::Fr) langCode = "fr";
        else if (lang == Lang::De) langCode = "de";
        f << "lang=" << langCode << "\n";
        f << "theme=" << (theme == ThemeMode::Light ? 1 : 0) << "\n";
        f << "dark=" << (isDarkUi() ? "1" : "0") << "\n";
        f << "accent=" << accentIdx << "\n";
        f << "adaptive_color=" << (adaptiveSiteColor ? "1" : "0") << "\n";
        f << "mobile=" << (mobileMode ? "1" : "0") << "\n";
        f << "adblock=" << (adBlockEnabled ? "1" : "0") << "\n";
        f << "zoom=" << defaultZoomPct << "\n";
        f << "search=" << static_cast<int>(searchEngine) << "\n";
        f << "aspect=" << static_cast<int>(videoAspect) << "\n";
        f << "vqual=" << static_cast<int>(videoQuality) << "\n";
        f << "lite=" << (liteMode ? "1" : "0") << "\n";
        f << "glass=" << (glassButtons ? "1" : "0") << "\n";
        f << "imgopt=" << (limitImages ? "1" : "0") << "\n";
        f << "startpage=" << (useStartPage ? "1" : "0") << "\n";
        f << "username=" << userName << "\n";
        f << "avatar_url=" << avatarUrl << "\n";
        f << "bottom_off=" << bottomAutoOffSec << "\n";
        f << "dtap_wake=" << (doubleTapWake ? "1" : "0") << "\n";
        f << "perfmon=" << (showPerfMonitor ? "1" : "0") << "\n";
        f << "spatial_nav=" << (spatialNav ? "1" : "0") << "\n";
        f << "fps30=" << (cap30Fps ? "1" : "0") << "\n";
        f << "js=" << (jsEnabled ? "1" : "0") << "\n";
        f << "dbg_power=" << static_cast<int>(dbgPowerMode) << "\n";
        f << "welcome_ver=" << welcomeVer << "\n";
        f << "last_seen_ver=" << lastSeenVer << "\n";
        f << "dbg_force_1gb=" << (dbgForce1Gb ? "1" : "0") << "\n";
        f << "dbg_ua=" << static_cast<int>(dbgUaMode) << "\n";
    }

    void loadAppIcon() {
        char exeBuf[512] = {};
        ssize_t n = readlink("/proc/self/exe", exeBuf, sizeof(exeBuf) - 1);
        if (n > 0) exeBuf[n] = '\0';

        // Fast zero-dependency raw RGBA loader (128x128x4 = 65536 bytes) — immune to gdk-pixbuf loader issues!
        std::vector<std::string> rawCands;
        if (n > 0) rawCands.push_back((fs::path(exeBuf).parent_path() / "banana_splash.rgba").string());
        rawCands.push_back("./banana_splash.rgba");
        rawCands.push_back("banana_splash.rgba");
        for (const auto& rp : rawCands) {
            std::ifstream rf(rp, std::ios::binary);
            if (!rf) continue;
            std::vector<uint8_t> buf(kAppIconSize * kAppIconSize * 4);
            if (rf.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()))) {
                appIconRgba = std::move(buf);
                appIconReadyToUpload = true;
                std::fprintf(stderr, "[icon] Loaded raw RGBA splash: %s\n", rp.c_str());
                return;
            }
        }

        std::vector<std::string> candidates;
        for (const char* fname : {"banana_splash.png", "icon.png"}) {
            if (n > 0) {
                fs::path exeDir = fs::path(exeBuf).parent_path();
                candidates.push_back((exeDir / fname).string());
            }
            candidates.push_back(std::string("./") + fname);
            candidates.push_back(fname);
        }
        for (const auto& p : candidates) {
            if (!fs::exists(p)) continue;
            GError* err = nullptr;
            GdkPixbuf* raw = gdk_pixbuf_new_from_file_at_scale(p.c_str(), kAppIconSize, kAppIconSize, TRUE, &err);
            if (raw) {
                GdkPixbuf* rgbaPb = gdk_pixbuf_get_has_alpha(raw)
                                        ? static_cast<GdkPixbuf*>(g_object_ref(raw))
                                        : gdk_pixbuf_add_alpha(raw, FALSE, 0, 0, 0);
                int w = gdk_pixbuf_get_width(rgbaPb);
                int h = gdk_pixbuf_get_height(rgbaPb);
                int stride = gdk_pixbuf_get_rowstride(rgbaPb);
                const guchar* px = gdk_pixbuf_get_pixels(rgbaPb);
                appIconRgba.assign(kAppIconSize * kAppIconSize * 4, 0);
                int offX = (kAppIconSize - w) / 2;
                int offY = (kAppIconSize - h) / 2;
                for (int y = 0; y < h && (y + offY) < kAppIconSize; ++y) {
                    if (y + offY < 0) continue;
                    int copyW = std::min(w, kAppIconSize - std::max(0, offX));
                    int dstX = std::max(0, offX);
                    int srcX = (offX < 0) ? -offX : 0;
                    if (copyW > 0) {
                        std::memcpy(&appIconRgba[((y + offY) * kAppIconSize + dstX) * 4],
                                    px + y * stride + srcX * 4,
                                    static_cast<size_t>(copyW) * 4);
                    }
                }
                appIconReadyToUpload = true;
                g_object_unref(rgbaPb);
                g_object_unref(raw);
                return;
            }
            if (err) g_error_free(err);
        }
    }

    void loadLocalAvatar() {
        // Priority 1: custom user image placed on SD card (userdata/avatar.png / .jpg)
        static const char* kCustomFiles[] = {"/avatar.png", "/avatar.jpg", "/avatar.jpeg"};
        for (const char* suffix : kCustomFiles) {
            std::string p = dataDir + suffix;
            if (!fs::exists(p)) continue;
            GError* err = nullptr;
            GdkPixbuf* raw = gdk_pixbuf_new_from_file_at_scale(p.c_str(), kAvatarSize, kAvatarSize, FALSE, &err);
            if (raw) {
                GdkPixbuf* rgbaPb = gdk_pixbuf_get_has_alpha(raw)
                                        ? static_cast<GdkPixbuf*>(g_object_ref(raw))
                                        : gdk_pixbuf_add_alpha(raw, FALSE, 0, 0, 0);
                int stride = gdk_pixbuf_get_rowstride(rgbaPb);
                const guchar* px = gdk_pixbuf_get_pixels(rgbaPb);
                avatarRgba.resize(kAvatarSize * kAvatarSize * 4);
                for (int y = 0; y < kAvatarSize; ++y) {
                    std::memcpy(&avatarRgba[y * kAvatarSize * 4], px + y * stride, kAvatarSize * 4);
                }
                avatarReadyToUpload = true;
                avatarSource = "local";
                g_object_unref(rgbaPb);
                g_object_unref(raw);
                return;
            }
            if (err) g_error_free(err);
        }
        // Priority 2: cached Google avatar (userdata/avatar.rgba)
        std::string cached = dataDir + "/avatar.rgba";
        std::ifstream f(cached, std::ios::binary);
        if (f) {
            std::vector<uint8_t> buf(kAvatarSize * kAvatarSize * 4);
            if (f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()))) {
                avatarRgba = std::move(buf);
                avatarReadyToUpload = true;
                avatarSource = "google";
            }
        }
    }

    void fetchAvatarFromUrl(const std::string& url) {
        if (!soupSession || url.empty() || avatarFetchInFlight || avatarSource == "local") return;
        if (url == avatarUrl && (avatarTexId != 0 || avatarReadyToUpload)) return;
        avatarFetchInFlight = true;
        avatarUrl = url;
        SoupMessage* msg = soup_message_new("GET", url.c_str());
        if (!msg) { avatarFetchInFlight = false; return; }
        soup_session_send_and_read_async(soupSession, msg, G_PRIORITY_LOW, nullptr, OnAvatarFetched, this);
        g_object_unref(msg);
    }

    void loadBookmarks() {
        bookmarks.clear();
        std::ifstream f(dataDir + "/bookmarks.txt");
        std::string line;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto tab = line.find('\t');
            if (tab == std::string::npos) continue;
            std::string title = line.substr(0, tab);
            std::string rest = line.substr(tab + 1);
            std::string url = rest;
            BookmarkUaMode ua = BookmarkUaMode::Default;
            bool autoRd = false;
            bool noJs = false;
            auto tab2 = rest.find('\t');
            if (tab2 != std::string::npos) {
                url = rest.substr(0, tab2);
                std::string flags = rest.substr(tab2 + 1);
                size_t p = 0;
                int fi = 0;
                while (true) {
                    size_t q = flags.find('\t', p);
                    std::string tok = flags.substr(p, (q == std::string::npos) ? std::string::npos : q - p);
                    if (fi == 0) {
                        if (tok == "M" || tok == "1") ua = BookmarkUaMode::Mobile;
                        else if (tok == "D" || tok == "2") ua = BookmarkUaMode::Desktop;
                    } else if (tok == "R" || tok == "1") {
                        autoRd = true;
                    } else if (tok == "J") {
                        noJs = true;
                    }
                    if (q == std::string::npos) break;
                    p = q + 1;
                    ++fi;
                }
            }
            if (!url.empty()) bookmarks.push_back({title, url, ua, autoRd, noJs});
        }
        if (bookmarks.empty()) {
            bookmarks = {
                {"DuckDuckGo Lite",   "https://lite.duckduckgo.com", BookmarkUaMode::Default, false},
                {"YouTube Mobile",    "https://m.youtube.com", BookmarkUaMode::Mobile, false},
                {"Wikipedia",         "https://pt.m.wikipedia.org", BookmarkUaMode::Default, false},
                {"Telegram Web K",    "https://web.telegram.org/k/", BookmarkUaMode::Default, false},
                {"BananaLinux",       "https://github.com/JorreFog/BananaLinux", BookmarkUaMode::Default, false},
                {"RetroAchievements", "https://retroachievements.org", BookmarkUaMode::Default, false}
            };
            saveBookmarks();
        }
        for (const auto& b : bookmarks) preloadFaviconFromDisk(b.url);
    }

    void saveBookmarks() {
        fs::create_directories(dataDir);
        std::ofstream f(dataDir + "/bookmarks.txt", std::ios::trunc);
        for (const auto& b : bookmarks) {
            std::string cleanTitle = b.title;
            for (char& c : cleanTitle) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
            f << cleanTitle << "\t" << b.url;
            if (b.uaMode != BookmarkUaMode::Default || b.autoReader || b.noJs) {
                const char* uaCode = (b.uaMode == BookmarkUaMode::Mobile) ? "M"
                                   : ((b.uaMode == BookmarkUaMode::Desktop) ? "D" : "A");
                f << "\t" << uaCode;
                f << "\t" << (b.autoReader ? "R" : "-");
                if (b.noJs) f << "\tJ";
            }
            f << "\n";
        }
    }

    void loadHistory() {
        history.clear();
        std::ifstream f(dataDir + "/history.txt");
        std::string line;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto tab = line.find('\t');
            if (tab == std::string::npos) continue;
            std::string title = line.substr(0, tab);
            std::string url = line.substr(tab + 1);
            if (!url.empty()) history.push_back({title, url});
        }
        for (const auto& h : history) preloadFaviconFromDisk(h.url);
    }

    void recordHistory(const std::string& title, const std::string& url) {
        if (url.empty() || url == "about:blank") return;
        history.erase(std::remove_if(history.begin(), history.end(),
                      [&](const Bookmark& b) { return b.url == url; }), history.end());
        std::string t = title.empty() ? ExtractDomain(url) : title;
        history.insert(history.begin(), {t, url});
        if (history.size() > 40) history.resize(40);
        historyDirty = true;
    }

    void flushHistoryNow() {
        if (!historyDirty) return;
        historyDirty = false;
        fs::create_directories(dataDir);
        std::ofstream f(dataDir + "/history.txt", std::ios::trunc);
        for (const auto& h : history) {
            std::string ct = h.title;
            for (char& c : ct) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
            f << ct << "\t" << h.url << "\n";
        }
    }

    void saveSession(bool flushNow = false) {
        if (tabs.empty()) return;
        sessionDirty = true;
        if (!flushNow) return;
        sessionDirty = false;
        fs::create_directories(dataDir);
        std::ofstream f(dataDir + "/session.txt", std::ios::trunc);
        f << "active=" << activeTabIdx << "\n";
        for (const WebTab* t : tabs) {
            if (!t->url.empty()) f << t->url << "\n";
        }
    }

    void flushPendingDiskWrites() {
        if (sessionDirty) saveSession(true);
        if (historyDirty) flushHistoryNow();
    }

    void restoreSessionOrDefault() {
        std::ifstream f(dataDir + "/session.txt");
        std::string line;
        int savedActive = 0;
        std::vector<std::string> urls;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("active=", 0) == 0) {
                savedActive = std::atoi(line.c_str() + 7);
            } else if (line.rfind("http://", 0) == 0 || line.rfind("https://", 0) == 0) {
                urls.push_back(line);
            }
        }
        if (urls.empty()) {
            newTab(useStartPage ? "" : SearchEngineHome(searchEngine));
            return;
        }
        int focusIdx = std::clamp(savedActive, 0, static_cast<int>(urls.size()) - 1);
        for (int i = 0; i < static_cast<int>(urls.size()); ++i) {
            // Lazy-load session restore: inactive tabs start hibernated (URL + title only)
            newTab(urls[i], false, i != focusIdx);
        }
        activeTabIdx = focusIdx;
        syncUrlBuf();
        updateTabActivityStates();
    }

    void preloadFaviconFromDisk(const std::string& url) {
        std::string dom = ExtractDomain(url);
        if (dom.empty()) return;
        auto& entry = favicons[dom];
        if (entry.texId != 0 || entry.readyToUpload) return;

        std::string path = favDir + "/" + SanitizeFilename(dom) + ".rgba";
        std::ifstream f(path, std::ios::binary);
        if (!f) return;
        std::vector<uint8_t> buf(kFavSize * kFavSize * 4);
        if (f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()))) {
            entry.rgba = std::move(buf);
            entry.readyToUpload = true;
            entry.requested = true;
        }
    }

    void requestFavicon(const std::string& pageUrl) {
        if (!soupSession) return;
        std::string dom = ExtractDomain(pageUrl);
        if (dom.empty()) return;
        preloadFaviconFromDisk(pageUrl);
        auto& entry = favicons[dom];
        if (entry.requested || entry.texId != 0 || entry.readyToUpload) return;
        entry.requested = true;

        std::string favUrl = "https://" + dom + "/favicon.ico";

        SoupMessage* msg = soup_message_new("GET", favUrl.c_str());
        if (!msg) return;
        auto* ctx = new FaviconFetchCtx{this, dom};
        soup_session_send_and_read_async(soupSession, msg, G_PRIORITY_LOW, nullptr, OnFaviconFetched, ctx);
        g_object_unref(msg);
    }

    void uploadPendingFavicons() {
        if (!hasGl) return;
        if (avatarReadyToUpload && avatarRgba.size() == kAvatarSize * kAvatarSize * 4) {
            if (avatarTexId == 0) glGenTextures(1, &avatarTexId);
            glBindTexture(GL_TEXTURE_2D, avatarTexId);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kAvatarSize, kAvatarSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, avatarRgba.data());
            glBindTexture(GL_TEXTURE_2D, 0);
            avatarReadyToUpload = false;
            markBottomDirty(2);
        }
        for (auto& kv : favicons) {
            auto& e = kv.second;
            if (!e.readyToUpload || e.rgba.size() != kFavSize * kFavSize * 4) continue;
            if (e.texId == 0) {
                glGenTextures(1, &e.texId);
                glBindTexture(GL_TEXTURE_2D, e.texId);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kFavSize, kFavSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, e.rgba.data());
                glBindTexture(GL_TEXTURE_2D, 0);
            }
            e.readyToUpload = false;
            markBottomDirty(2);
        }
    }

    void navigate(const std::string& rawUrl, BookmarkUaMode forcedUa = BookmarkUaMode::Default, bool forcedAutoReader = false) {
        if (rawUrl.empty()) return;
        std::string url = rawUrl;
        if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
            if (url.find('.') == std::string::npos || url.find(' ') != std::string::npos) {
                std::string q;
                for (unsigned char c : url) {
                    if (std::isalnum(c) || c == '-' || c == '_' || c == '.') q.push_back(static_cast<char>(c));
                    else if (c == ' ') q.push_back('+');
                    else {
                        char hex[4];
                        std::snprintf(hex, sizeof(hex), "%%%02X", c);
                        q += hex;
                    }
                }
                url = SearchEngineQueryUrl(searchEngine, q);
            } else {
                url = "https://" + url;
            }
        }
        WebTab* t = currentTab();
        resetFullscreenOnContextSwitch();
        BookmarkUaMode nextUa = (forcedUa != BookmarkUaMode::Default) ? forcedUa : findBookmarkUaMode(url);
        t->uaOverride = nextUa;
        url = RewriteUrlForMode(url, isTabMobile(t));
        t->readerModeActive = false;
        t->pendingAutoReader = forcedAutoReader || findBookmarkAutoReader(url);
        t->jsDisabled = findBookmarkNoJs(url);
        t->readerOrigUrl.clear();
        const bool domainChanged = (!t->url.empty() && ExtractDomain(t->url) != ExtractDomain(url));
        if (domainChanged) {
            t->hasSiteColor = false;
        }
        // Profile 1GB (no swap): recycle WPEWebProcess only under real RAM pressure (MemAvailable < 200MB or WebProcess RSS > 260MB),
        // avoiding unnecessary process teardown when plenty of RAM is free!
        static const bool s_envForceRecycle = []() {
            const char* e = std::getenv("BANANA_FORCE_RECYCLE");
            return e && e[0] == '1';
        }();
        const size_t availNowMb = isProfile1Gb() ? GetMemAvailableMb() : 9999u;
        const size_t webRssNowMb = (isProfile1Gb() && domainChanged) ? GetWpeWebProcessRssMb() : 0u;
        const bool shouldRecycle1Gb = !safeMode && isProfile1Gb() && !t->is_hibernated && t->webView && !t->url.empty() &&
            ((domainChanged && (availNowMb < 200 || webRssNowMb > 260 || s_envForceRecycle)) || availNowMb < 150);

        t->crashCount = 0;
        if (shouldRecycle1Gb) {
            std::fprintf(stderr, "[mem] Recycling WPEWebProcess in-tab (domainChanged=%d avail=%zuMB webRSS=%zuMB) -> %s\n",
                         domainChanged ? 1 : 0, availNowMb, webRssNowMb, url.c_str());
            t->intentionalRecycle = true;
            t->state = TabLifecycleState::RECYCLING;
            webkit_web_view_stop_loading(t->webView);
            // Release all DMA-BUF/EGL frame entries and advance generation BEFORE killing the old WPEWebProcess!
            detachTabFramesBeforeProcessReset(t, true);
            webkit_web_view_terminate_web_process(t->webView);
            malloc_trim(0);
            LogMemoryTelemetry("RecycleWebProcess", t->url);
            WebKitSettings* ws = webkit_web_view_get_settings(t->webView);
            webkit_settings_set_user_agent(ws, SelectUserAgentForUrl(isTabMobile(t), url, dbgUaMode));
            webkit_settings_set_enable_javascript(ws, (jsEnabled && !t->jsDisabled) ? TRUE : FALSE);
            t->url = url;
            t->state = TabLifecycleState::STARTING;
            webkit_web_view_load_uri(t->webView, url.c_str());
        } else if (t->is_hibernated || !t->webView) {
            t->url = url;
            wakeTab(t);
        } else if (t->webView) {
            WebKitSettings* ws = webkit_web_view_get_settings(t->webView);
            webkit_settings_set_user_agent(ws, SelectUserAgentForUrl(isTabMobile(t), url, dbgUaMode));
            webkit_settings_set_enable_javascript(ws, (jsEnabled && !t->jsDisabled) ? TRUE : FALSE);
            t->url = url;
            if (!t->hasValidFrame || t->state == TabLifecycleState::ERROR) {
                t->state = TabLifecycleState::STARTING;
            }
            webkit_web_view_load_uri(t->webView, url.c_str());
        }
        t->loading = true;
        t->loadFinished = false;
        t->loadProgress = 0.08;
        if (!t->hasValidFrame) {
            t->framesReceived = 0;
        }
        t->startPageFinishAtMs = 0;
        t->startPageNavStartMs = SDL_GetTicks();
        if (t->showStartPage) {
            // Keep showing Start Page with animated progress bar until the target page finishes loading (or paints)!
            t->startPageLoading = true;
        }
        scrollVelX = 0.0f;
        scrollVelY = 0.0f;
        syncUrlBuf();
        saveSession();
    }

    void wakeTab(WebTab* t) {
        if (!t || t->webView) return;
        {
            std::lock_guard<std::mutex> lk(g_dmabufMtx);
            t->generation++;
            t->blockOldProcessCommits = false;
        }
        t->is_hibernated = false;
        t->state = TabLifecycleState::STARTING;
        t->hasValidFrame = false;
        t->framesReceived = 0;
        t->loading = true;
        t->loadFinished = false;
        t->loadProgress = 0.08;
        t->lastActiveMs = SDL_GetTicks();

        WebKitWebViewBackend* wkBackend = nullptr;
        if (useDmabufPool) {
            t->dmabufPool = wpe_view_backend_dmabuf_pool_fdo_create(
                &kDmabufPoolClient, t, static_cast<uint32_t>(g_webW), static_cast<uint32_t>(g_webH));
            t->wpeBackend = wpe_view_backend_dmabuf_pool_fdo_get_view_backend(t->dmabufPool);
            if (t->wpeBackend) {
                wpe_view_backend_dispatch_set_size(t->wpeBackend, static_cast<uint32_t>(g_webW), static_cast<uint32_t>(g_webH));
            }
            wkBackend = webkit_web_view_backend_new(
                t->wpeBackend,
                SafeDestroyDmabufPool,
                t->dmabufPool
            );
        } else {
            if (useEgl) {
                t->exportable = wpe_view_backend_exportable_fdo_egl_create(
                    &kFdoEglClient, t, static_cast<uint32_t>(g_webW), static_cast<uint32_t>(g_webH));
            } else {
                t->exportable = wpe_view_backend_exportable_fdo_create(
                    &kFdoClient, t, static_cast<uint32_t>(g_webW), static_cast<uint32_t>(g_webH));
            }
            t->wpeBackend = wpe_view_backend_exportable_fdo_get_view_backend(t->exportable);
            if (t->wpeBackend) {
                wpe_view_backend_dispatch_set_size(t->wpeBackend, static_cast<uint32_t>(g_webW), static_cast<uint32_t>(g_webH));
            }
            wkBackend = webkit_web_view_backend_new(
                t->wpeBackend,
                reinterpret_cast<GDestroyNotify>(wpe_view_backend_exportable_fdo_destroy),
                t->exportable
            );
        }
        t->webView = WEBKIT_WEB_VIEW(g_object_new(
            WEBKIT_TYPE_WEB_VIEW,
            "backend", wkBackend,
            "web-context", webContext,
            "network-session", networkSession,
            "user-content-manager", contentManager,
            nullptr
        ));
        applySettingsToTab(t);
        webkit_web_view_set_is_muted(t->webView, FALSE);

        g_signal_connect(t->webView, "notify::uri", G_CALLBACK(OnUriChanged), this);
        g_signal_connect(t->webView, "notify::title", G_CALLBACK(OnTitleChanged), this);
        g_signal_connect(t->webView, "notify::estimated-load-progress", G_CALLBACK(OnProgressChanged), this);
        g_signal_connect(t->webView, "load-changed", G_CALLBACK(OnLoadChanged), this);
        g_signal_connect(t->webView, "load-failed", G_CALLBACK(OnLoadFailed), this);
        g_signal_connect(t->webView, "web-process-terminated", G_CALLBACK(OnWebProcessTerminated), this);
        g_signal_connect(t->webView, "enter-fullscreen", G_CALLBACK(+[](WebKitWebView* view, gpointer ud) -> gboolean {
            auto* a = static_cast<AppState*>(ud);
            a->isFullscreen = true;
            a->markBottomDirty(2);
            // Do NOT call webkit_web_view_set_zoom_level() here: mid-transition zoom resize aborts fullscreen on YouTube!
            EvalJs(view, "if(window.__bananaSetFs)window.__bananaSetFs(true);else document.documentElement.classList.add('banana-fs-active');");
            a->applyVideoAspectToView(view);
            return FALSE;
        }), this);
        g_signal_connect(t->webView, "leave-fullscreen", G_CALLBACK(+[](WebKitWebView* view, gpointer ud) -> gboolean {
            auto* a = static_cast<AppState*>(ud);
            a->isFullscreen = false;
            a->markBottomDirty(2);
            EvalJs(view, "if(window.__bananaSetFs)window.__bananaSetFs(false);else document.documentElement.classList.remove('banana-fs-active');");
            return FALSE;
        }), this);
        g_signal_connect(t->webView, "permission-request", G_CALLBACK(+[](WebKitWebView* view, WebKitPermissionRequest* req, gpointer ud) -> gboolean {
            auto* a = static_cast<AppState*>(ud);
            if (!req) return FALSE;
            if (WEBKIT_IS_USER_MEDIA_PERMISSION_REQUEST(req)) {
                auto* umReq = WEBKIT_USER_MEDIA_PERMISSION_REQUEST(req);
                if (webkit_user_media_permission_is_for_audio_device(umReq)) {
                    if (a->pendingPermReq) {
                        webkit_permission_request_deny(a->pendingPermReq);
                        g_object_unref(a->pendingPermReq);
                    }
                    a->pendingPermReq = WEBKIT_PERMISSION_REQUEST(g_object_ref(req));
                    const gchar* uri = webkit_web_view_get_uri(view);
                    a->pendingPermOrigin = uri ? ExtractDomain(uri) : "site";
                    if (a->pendingPermOrigin.empty()) a->pendingPermOrigin = "site";
                    if (a->cinemaMode) a->setCinemaMode(false);
                    a->markBottomDirty(3);
                    std::fprintf(stderr, "[perm] Microphone permission requested by %s\n", a->pendingPermOrigin.c_str());
                    return TRUE;
                }
            }
            webkit_permission_request_deny(req);
            return TRUE;
        }), this);

        if (!t->url.empty()) {
            webkit_web_view_load_uri(t->webView, t->url.c_str());
        } else {
            t->loading = false;
            t->loadFinished = true;
            t->loadProgress = 0.0;
        }
    }

    WebTab* newTab(const std::string& url = "", bool persist = true, bool lazyHibernated = false) {
        bool openStart = (!lazyHibernated && url.empty() && useStartPage && hasGl);
        std::string targetUrl = openStart ? "" : (url.empty() ? SearchEngineHome(searchEngine) : url);
        auto* t = new WebTab();
        {
            std::lock_guard<std::mutex> lk(g_dmabufMtx);
            g_liveTabs.insert(t);
        }
        t->id = nextTabId++;
        t->url = targetUrl;
        t->uaOverride = findBookmarkUaMode(targetUrl);
        t->jsDisabled = findBookmarkNoJs(targetUrl);
        std::string dom = ExtractDomain(targetUrl);
        t->title = (!dom.empty() && lazyHibernated) ? dom : S(lang).newTab;
        t->zoomPct = defaultZoomPct;
        t->lastActiveMs = SDL_GetTicks();
        t->showStartPage = openStart;
        t->startPageLoading = false;
        if (!useEgl) {
            t->rgbaBuf.assign(static_cast<size_t>(g_webW) * g_webH, 0xFFFFFFFFu);
        }

        if (hasGl) {
            GLenum fmt = g_hasBgraExt ? GL_BGRA_EXT : GL_RGBA;
            glGenTextures(1, &t->texId);
            glBindTexture(GL_TEXTURE_2D, t->texId);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, fmt, g_webW, g_webH, 0, fmt, GL_UNSIGNED_BYTE,
                         useEgl ? nullptr : t->rgbaBuf.data());
            glBindTexture(GL_TEXTURE_2D, 0);
        }

        if (lazyHibernated) {
            t->is_hibernated = true;
            t->state = TabLifecycleState::HIBERNATED;
            t->loading = false;
            t->loadFinished = false;
            tabs.push_back(t);
            return t;
        }

        WebTab* prevTab = tabs.empty() ? nullptr : currentTab();
        if (prevTab) pauseMediaInTab(prevTab);
        resetFullscreenOnContextSwitch();
        if (isProfile1Gb() && prevTab && !prevTab->is_hibernated) {
            hibernateTab(prevTab);
        }

        wakeTab(t);
        tabs.push_back(t);
        activeTabIdx = static_cast<int>(tabs.size()) - 1;
        syncUrlBuf();
        if (openStart) {
            urlBuf[0] = '\0';
            typeToPage = false;
            editingProfileName = false;
            mode = DeckMode::Keyboard;
        }
        updateTabActivityStates();
        hibernateInactiveTabs(isProfile1Gb());
        if (persist) saveSession();
        return t;
    }

    void closeTab(int idx) {
        if (tabs.size() <= 1) return;
        if (idx == activeTabIdx && isFullscreen) {
            isFullscreen = false;
            markBottomDirty(2);
        }
        WebTab* t = tabs[idx];
        tabs.erase(tabs.begin() + idx);
        teardownTabView(t);
        {
            std::lock_guard<std::mutex> lk(g_dmabufMtx);
            g_liveTabs.erase(t);
        }
        if (t->texId) glDeleteTextures(1, &t->texId);
        delete t;
        malloc_trim(0);

        if (idx < activeTabIdx) {
            activeTabIdx--;
        }
        if (activeTabIdx >= static_cast<int>(tabs.size())) {
            activeTabIdx = static_cast<int>(tabs.size()) - 1;
        }
        if (activeTabIdx < 0) activeTabIdx = 0;
        if (tabs[activeTabIdx]->is_hibernated) {
            wakeTab(tabs[activeTabIdx]);
        }
        syncUrlBuf();
        updateTabActivityStates();
        markBottomDirty(3);
        saveSession();
    }

    void dispatchSmoothScroll(double dx, double dy, int ix = -1, int iy = -1) {
        if (!std::isfinite(dx) || !std::isfinite(dy)) return;
        if (std::abs(dx) < 0.01 && std::abs(dy) < 0.01) return;
        WebTab* t = tabs.empty() ? nullptr : currentTab();
        if (!canDispatchWebInput(t)) return;
        if (ix < 0) ix = g_webW / 2;
        else ix = std::clamp(PanelToWebX(static_cast<float>(ix)), 0, g_webW - 1);
        if (iy < 0) iy = g_webH / 2;
        else iy = std::clamp(PanelToWebY(static_cast<float>(iy)), 0, g_webH - 1);
        dx = std::clamp(dx, -2000.0, 2000.0);
        dy = std::clamp(dy, -2000.0, 2000.0);
        struct wpe_input_axis_2d_event scroll{};
        scroll.base.type = static_cast<enum wpe_input_axis_event_type>(
            wpe_input_axis_event_type_motion_smooth | wpe_input_axis_event_type_mask_2d
        );
        scroll.base.time = SDL_GetTicks();
        scroll.base.x = ix;
        scroll.base.y = iy;
        scroll.x_axis = dx;
        scroll.y_axis = dy;
        wpe_view_backend_dispatch_axis_event(t->wpeBackend, &scroll.base);
    }

    void dispatchKeySym(uint32_t keySym, uint32_t hwCode = 0) {
        WebTab* t = tabs.empty() ? nullptr : currentTab();
        if (!canDispatchWebInput(t)) return;
        uint32_t ms = SDL_GetTicks();
        struct wpe_input_keyboard_event down = { ms, keySym, hwCode, true, 0 };
        struct wpe_input_keyboard_event up   = { ms + 10, keySym, hwCode, false, 0 };
        wpe_view_backend_dispatch_keyboard_event(t->wpeBackend, &down);
        wpe_view_backend_dispatch_keyboard_event(t->wpeBackend, &up);
    }

    void sendUtf8ToPage(const std::string& utf8) {
        for (uint32_t cp : DecodeUtf8Codepoints(utf8)) {
            uint32_t ks = wpe_unicode_to_key_code(cp);
            if (ks == 0) ks = cp;
            dispatchKeySym(ks, cp);
        }
    }

    void queueZoomChange(int newPct, bool saveAsDefault = false) {
        WebTab* t = currentTab();
        t->zoomPct = std::clamp(newPct, 60, 180);
        t->zoomDirty = true;
        t->zoomApplyAtMs = SDL_GetTicks() + 200; // 200ms debounce avoids stacked reflow freezes
        if (saveAsDefault) {
            defaultZoomPct = t->zoomPct;
            saveSettings();
        }
        markBottomDirty(2);
    }
};

static void MarkUserActivity(AppState& app) {
    app.lastActivityMs = SDL_GetTicks();
}

static void MarkBottomDirty(AppState& app, int frames) {
    app.markBottomDirty(frames);
}

static bool WakeCinemaModeIfActive(AppState& app, bool down, bool prevDown) {
    if (app.cinemaMode) {
        if (down && !prevDown) {
            uint32_t now = SDL_GetTicks();
            if (!app.doubleTapWake) {
                app.setCinemaMode(false);
                app.cinemaWakeSwallow = true;
            } else if (app.lastCinemaTapMs > 0 && (now - app.lastCinemaTapMs <= 450)) {
                app.setCinemaMode(false);
                app.cinemaWakeSwallow = true;
            } else {
                app.lastCinemaTapMs = now;
            }
        }
        return true;
    }
    if (app.cinemaWakeSwallow) {
        if (!down) app.cinemaWakeSwallow = false;
        return true;
    }
    uint32_t now = SDL_GetTicks();
    app.lastBottomTouchMs = now;
    if (down) app.cpuBoost.touchBoost(now);
    return false;
}

static void DispatchTopTouch(AppState& app, float x, float y, bool down, bool prevDown) {
    if (app.tabs.empty()) return;
    WebTab* t = app.currentTab();
    uint32_t ms = SDL_GetTicks();
    if (down) app.cpuBoost.touchBoost(ms);

    // Native Start Page touch hit-testing (bypasses WPE WebView while Start Page is visible)
    if (t->showStartPage) {
        if (down && !prevDown) {
            app.topTouchActive = true;
            app.topStartX = x;
            app.topStartY = y;
        } else if (!down && prevDown && app.topTouchActive) {
            app.topTouchActive = false;
            float dist = std::hypot(x - app.topStartX, y - app.topStartY);
            if (dist <= Sx(24.0f)) {
                float tx = app.topStartX;
                float ty = app.topStartY;
                if (app.startSearchRect.contains(tx, ty)) {
                    app.editingProfileName = false;
                    app.typeToPage = false;
                    app.mode = DeckMode::Keyboard;
                    app.markBottomDirty(3);
                } else if (app.startGoRect.contains(tx, ty)) {
                    if (app.urlBuf[0] != '\0') {
                        app.editingProfileName = false;
                        app.navigate(app.urlBuf);
                    } else {
                        app.editingProfileName = false;
                        app.typeToPage = false;
                        app.mode = DeckMode::Keyboard;
                        app.markBottomDirty(3);
                    }
                } else {
                    for (const auto& card : app.startCardRects) {
                        if (card.first.contains(tx, ty)) {
                            app.editingProfileName = false;
                            app.navigate(card.second);
                            break;
                        }
                    }
                }
            }
        }
        return;
    }

    if (t->state == TabLifecycleState::ERROR) {
        if (!down && prevDown) {
            app.reloadErrorTab(t);
        }
        return;
    }

    if (!app.canDispatchWebInput(t)) return;

    if (down && !prevDown) {
        // Touching immediately halts any ongoing kinetic momentum scroll
        bool wasGliding = (std::hypot(app.scrollVelX, app.scrollVelY) > 7.0f);
        app.scrollVelX = 0.0f;
        app.scrollVelY = 0.0f;
        app.pendingScrollDx = 0.0;
        app.pendingScrollDy = 0.0;

        if (ms - app.lastTopTapUpMs < 60 && !wasGliding) {
            app.topTouchActive = false;
            return;
        }
        app.topTouchActive = true;
        app.topStartX = x;
        app.topStartY = y;
        app.topLastX = x;
        app.topLastY = y;
        app.topDragging = wasGliding; // tapping to stop a fast fling doesn't accidentally click a link
        if (!app.typeToPage) {
            app.typeToPage = true;
            app.markBottomDirty(2);
        }
        // NOTE: Do NOT dispatch mouse pointer motion on finger-down!
        // Sending mouse hover before tap made m.youtube.com show controls on down and immediately hide them on tap-up!
    } else if (down && prevDown) {
        if (!app.topTouchActive) return;
        float dx = x - app.topLastX;
        float dy = y - app.topLastY;
        // 18px Euclidean deadzone prevents thumb wobble during taps from cancelling clicks!
        float dist = std::hypot(x - app.topStartX, y - app.topStartY);
        if (!app.topDragging && dist > Sx(18.0f)) {
            app.topDragging = true;
        }
        if (app.topDragging && (std::abs(dx) >= 0.8f || std::abs(dy) >= 0.8f)) {
            // Vertical axis lock: eliminates micro horizontal jitter/reflow when swiping up/down!
            float effDx = (std::abs(dy) > 1.8f * std::abs(dx)) ? 0.0f : dx;
            double sx = static_cast<double>(effDx) * 1.45;
            double sy = static_cast<double>(dy) * 1.45;
            // Lock scroll target to initial touch-down position (topStartX/Y) so dragging & momentum NEVER jump between split panes (e.g. Discord channels vs chat)!
            app.pendingScrollDx += sx;
            app.pendingScrollDy += sy;
            app.pendingScrollX = static_cast<int32_t>(std::clamp(app.topStartX, 0.0f, static_cast<float>(g_panelW - 1)));
            app.pendingScrollY = static_cast<int32_t>(std::clamp(app.topStartY, 0.0f, static_cast<float>(g_panelH - 1)));
            app.scrollVelX = app.scrollVelX * 0.45f + static_cast<float>(sx) * 0.55f;
            app.scrollVelY = app.scrollVelY * 0.45f + static_cast<float>(sy) * 0.55f;
            app.topLastX = x;
            app.topLastY = y;
        }
    } else if (!down && prevDown) {
        if (!app.topTouchActive) return;
        app.topTouchActive = false;
        if (!app.topDragging) {
            app.lastTopTapUpMs = ms;
            app.scrollVelX = 0.0f;
            app.scrollVelY = 0.0f;
            // Dispatch tap at the EXACT initial aim point (topStartX/Y), mapped to internal WebKit render resolution!
            int32_t tapX = PanelToWebX(app.topStartX);
            int32_t tapY = PanelToWebY(app.topStartY);
            if (app.isTabMobile(t)) {
                struct wpe_input_touch_event_raw ptDown = { wpe_input_touch_event_type_down, ms, 0, tapX, tapY };
                struct wpe_input_touch_event evDown = { &ptDown, 1, wpe_input_touch_event_type_down, 0, ms, 0 };
                struct wpe_input_touch_event_raw ptUp = { wpe_input_touch_event_type_up, ms + 24, 0, tapX, tapY };
                struct wpe_input_touch_event evUp = { &ptUp, 1, wpe_input_touch_event_type_up, 0, ms + 24, 0 };
                wpe_view_backend_dispatch_touch_event(t->wpeBackend, &evDown);
                wpe_view_backend_dispatch_touch_event(t->wpeBackend, &evUp);
            } else {
                struct wpe_input_pointer_event evMove{};
                evMove.type = wpe_input_pointer_event_type_motion;
                evMove.time = ms;
                evMove.x = tapX;
                evMove.y = tapY;
                wpe_view_backend_dispatch_pointer_event(t->wpeBackend, &evMove);

                struct wpe_input_pointer_event evDown{};
                evDown.type = wpe_input_pointer_event_type_button;
                evDown.time = ms + 4;
                evDown.x = tapX;
                evDown.y = tapY;
                evDown.button = 1;
                evDown.state = 1;
                wpe_view_backend_dispatch_pointer_event(t->wpeBackend, &evDown);

                struct wpe_input_pointer_event evUp = evDown;
                evUp.time = ms + 28;
                evUp.state = 0;
                wpe_view_backend_dispatch_pointer_event(t->wpeBackend, &evUp);
            }
        } else {
            if (std::abs(app.scrollVelY) > 1.8f * std::abs(app.scrollVelX)) {
                app.scrollVelX = 0.0f;
            }
            app.scrollVelX = std::clamp(app.scrollVelX * 1.25f, -55.0f, 55.0f);
            app.scrollVelY = std::clamp(app.scrollVelY * 1.25f, -65.0f, 65.0f);
        }
        app.topDragging = false;
    }
}

static void DispatchTopCursorMove(AppState& app, float newX, float newY) {
    float clampedX = std::clamp(newX, 0.0f, static_cast<float>(g_panelW - 1));
    float clampedY = std::clamp(newY, 0.0f, static_cast<float>(g_panelH - 1));
    int32_t oldWx = PanelToWebX(app.cursorX);
    int32_t oldWy = PanelToWebY(app.cursorY);
    int32_t newWx = PanelToWebX(clampedX);
    int32_t newWy = PanelToWebY(clampedY);
    bool moved = !app.cursorInitialized || (newWx != oldWx) || (newWy != oldWy);

    app.cursorInitialized = true;
    app.cursorX = clampedX;
    app.cursorY = clampedY;
    uint32_t now = SDL_GetTicks();
    app.cursorVisible = true;
    app.cursorLastMoveMs = now;
    app.lastActivityMs = now;

    if (!moved || app.tabs.empty()) return;
    static uint32_t s_lastWebMotionMs = 0;
    if (now - s_lastWebMotionMs < 28u) return; // 60Hz visual cursor, ~35Hz DOM hover coalescing
    s_lastWebMotionMs = now;
    WebTab* t = app.currentTab();
    if (app.canDispatchWebInput(t)) {
        struct wpe_input_pointer_event ev{};
        ev.type = wpe_input_pointer_event_type_motion;
        ev.time = now;
        ev.x = newWx;
        ev.y = newWy;
        ev.button = 0;
        ev.state = 0;
        ev.modifiers = 0;
        wpe_view_backend_dispatch_pointer_event(t->wpeBackend, &ev);
    }
}

static void DispatchTopCursorClick(AppState& app, bool down, uint32_t button = 1, uint32_t timeOffsetMs = 0) {
    if (!app.cursorInitialized) {
        app.cursorX = g_panelW * 0.5f;
        app.cursorY = g_panelH * 0.5f;
        app.cursorInitialized = true;
    }
    uint32_t now = SDL_GetTicks();
    app.cursorVisible = true;
    app.cursorLastMoveMs = now;
    app.lastActivityMs = now;
    if (down) app.cpuBoost.touchBoost(now);

    if (app.tabs.empty()) return;
    WebTab* t = app.currentTab();

    if (t->showStartPage) {
        if (!down) {
            float tx = app.cursorX;
            float ty = app.cursorY;
            if (app.startSearchRect.contains(tx, ty)) {
                app.editingProfileName = false;
                app.trackpadMode = false;
                app.typeToPage = false;
                app.mode = DeckMode::Keyboard;
                app.markBottomDirty(3);
            } else if (app.startGoRect.contains(tx, ty)) {
                if (app.urlBuf[0] != '\0') {
                    app.editingProfileName = false;
                    app.navigate(app.urlBuf);
                } else {
                    app.editingProfileName = false;
                    app.trackpadMode = false;
                    app.typeToPage = false;
                    app.mode = DeckMode::Keyboard;
                    app.markBottomDirty(3);
                }
            } else {
                for (const auto& card : app.startCardRects) {
                    if (card.first.contains(tx, ty)) {
                        app.editingProfileName = false;
                        app.navigate(card.second);
                        break;
                    }
                }
            }
        }
        return;
    }

    if (t && t->state == TabLifecycleState::ERROR) {
        if (!down) app.reloadErrorTab(t);
        return;
    }
    if (!app.canDispatchWebInput(t)) return;
    if (down && !app.typeToPage) {
        app.typeToPage = true;
        app.markBottomDirty(2);
    }
    int32_t wx = PanelToWebX(app.cursorX);
    int32_t wy = PanelToWebY(app.cursorY);
    if (down) {
        struct wpe_input_pointer_event evMove{};
        evMove.type = wpe_input_pointer_event_type_motion;
        evMove.time = now + timeOffsetMs;
        evMove.x = wx;
        evMove.y = wy;
        wpe_view_backend_dispatch_pointer_event(t->wpeBackend, &evMove);
    }
    struct wpe_input_pointer_event ev{};
    ev.type = wpe_input_pointer_event_type_button;
    ev.time = now + timeOffsetMs + (down ? 2u : 0u);
    ev.x = wx;
    ev.y = wy;
    ev.button = button;
    ev.state = down ? 1 : 0;
    ev.modifiers = 0;
    wpe_view_backend_dispatch_pointer_event(t->wpeBackend, &ev);
}

static void OnFaviconFetched(GObject* source, GAsyncResult* res, gpointer userData) {
    auto* ctx = static_cast<FaviconFetchCtx*>(userData);
    GError* err = nullptr;
    GBytes* bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), res, &err);
    if (bytes) {
        gsize len = 0;
        const auto* data = static_cast<const guchar*>(g_bytes_get_data(bytes, &len));
        if (data && len > 0 && len < 2 * 1024 * 1024) {
            GdkPixbufLoader* loader = gdk_pixbuf_loader_new();
            GError* perr = nullptr;
            if (gdk_pixbuf_loader_write(loader, data, len, &perr) &&
                gdk_pixbuf_loader_close(loader, &perr)) {
                GdkPixbuf* raw = gdk_pixbuf_loader_get_pixbuf(loader);
                if (raw) {
                    GdkPixbuf* scaled = gdk_pixbuf_scale_simple(raw, kFavSize, kFavSize, GDK_INTERP_BILINEAR);
                    GdkPixbuf* rgbaPb = gdk_pixbuf_get_has_alpha(scaled)
                                            ? static_cast<GdkPixbuf*>(g_object_ref(scaled))
                                            : gdk_pixbuf_add_alpha(scaled, FALSE, 0, 0, 0);
                    int stride = gdk_pixbuf_get_rowstride(rgbaPb);
                    const guchar* px = gdk_pixbuf_get_pixels(rgbaPb);
                    std::vector<uint8_t> out(kFavSize * kFavSize * 4);
                    for (int y = 0; y < kFavSize; ++y) {
                        std::memcpy(&out[y * kFavSize * 4], px + y * stride, kFavSize * 4);
                    }
                    std::string path = ctx->app->favDir + "/" + SanitizeFilename(ctx->domain) + ".rgba";
                    std::ofstream f(path, std::ios::binary | std::ios::trunc);
                    if (f) f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));

                    auto& entry = ctx->app->favicons[ctx->domain];
                    entry.rgba = std::move(out);
                    entry.readyToUpload = true;
                    MarkUserActivity(*ctx->app);

                    g_object_unref(rgbaPb);
                    g_object_unref(scaled);
                }
            }
            if (perr) g_error_free(perr);
            g_object_unref(loader);
        }
        g_bytes_unref(bytes);
    }
    if (err) g_error_free(err);
    delete ctx;
}

static void OnAvatarFetched(GObject* source, GAsyncResult* res, gpointer userData) {
    auto* app = static_cast<AppState*>(userData);
    app->avatarFetchInFlight = false;
    GError* err = nullptr;
    GBytes* bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), res, &err);
    if (bytes) {
        gsize len = 0;
        const auto* data = static_cast<const guchar*>(g_bytes_get_data(bytes, &len));
        if (data && len > 0 && len < 4 * 1024 * 1024) {
            GdkPixbufLoader* loader = gdk_pixbuf_loader_new();
            GError* perr = nullptr;
            if (gdk_pixbuf_loader_write(loader, data, len, &perr) &&
                gdk_pixbuf_loader_close(loader, &perr)) {
                GdkPixbuf* raw = gdk_pixbuf_loader_get_pixbuf(loader);
                if (raw) {
                    GdkPixbuf* scaled = gdk_pixbuf_scale_simple(raw, kAvatarSize, kAvatarSize, GDK_INTERP_BILINEAR);
                    GdkPixbuf* rgbaPb = gdk_pixbuf_get_has_alpha(scaled)
                                            ? static_cast<GdkPixbuf*>(g_object_ref(scaled))
                                            : gdk_pixbuf_add_alpha(scaled, FALSE, 0, 0, 0);
                    int stride = gdk_pixbuf_get_rowstride(rgbaPb);
                    const guchar* px = gdk_pixbuf_get_pixels(rgbaPb);
                    std::vector<uint8_t> out(kAvatarSize * kAvatarSize * 4);
                    for (int y = 0; y < kAvatarSize; ++y) {
                        std::memcpy(&out[y * kAvatarSize * 4], px + y * stride, kAvatarSize * 4);
                    }
                    fs::create_directories(app->dataDir);
                    std::ofstream f(app->dataDir + "/avatar.rgba", std::ios::binary | std::ios::trunc);
                    if (f) f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));

                    app->avatarRgba = std::move(out);
                    app->avatarReadyToUpload = true;
                    app->avatarSource = "google";
                    app->saveSettings();
                    MarkUserActivity(*app);
                    std::fprintf(stderr, "[avatar] Cached Google avatar (%dx%d)\n", kAvatarSize, kAvatarSize);

                    g_object_unref(rgbaPb);
                    g_object_unref(scaled);
                }
            }
            if (perr) g_error_free(perr);
            g_object_unref(loader);
        }
        g_bytes_unref(bytes);
    }
    if (err) g_error_free(err);
}

static void OnDownloadStarted(WebKitNetworkSession*, WebKitDownload* download, gpointer userData) {
    auto* app = static_cast<AppState*>(userData);
    auto item = std::make_shared<DownloadItem>();
    item->filename = "download.bin";
    app->downloads.insert(app->downloads.begin(), item);
    if (app->downloads.size() > 25) {
        app->downloads.pop_back();
    }
    app->markBottomDirty(2);

    struct DlCtx {
        AppState* app;
        std::shared_ptr<DownloadItem> item;
    };
    auto* ctx = new DlCtx{app, item};
    g_object_set_data_full(G_OBJECT(download), "banana-dl-ctx", ctx, +[](gpointer p) {
        delete static_cast<DlCtx*>(p);
    });

    auto onDecideDest = +[](WebKitDownload* dl, gchar* suggested, gpointer ud) -> gboolean {
        auto* c = static_cast<DlCtx*>(ud);
        std::string fname = (suggested && suggested[0]) ? SanitizeFilename(suggested) : "download.bin";
        fs::create_directories(c->app->downloadDir);
        std::string fullPath = c->app->downloadDir + "/" + fname;
        c->item->filename = fname;
        c->item->destination = fullPath;
        webkit_download_set_destination(dl, fullPath.c_str());
        c->app->markBottomDirty(2);
        std::fprintf(stderr, "[download] Saving to %s\n", fullPath.c_str());
        return TRUE;
    };
    g_signal_connect(download, "decide-destination", G_CALLBACK(onDecideDest), ctx);

    g_signal_connect(download, "notify::estimated-progress",
        G_CALLBACK(+[](WebKitDownload* dl, GParamSpec*, gpointer ud) {
            auto* c = static_cast<DlCtx*>(ud);
            c->item->progress = webkit_download_get_estimated_progress(dl);
            c->app->markBottomDirty(2);
        }), ctx);

    g_signal_connect(download, "finished",
        G_CALLBACK(+[](WebKitDownload*, gpointer ud) {
            auto* c = static_cast<DlCtx*>(ud);
            c->item->progress = 1.0;
            c->item->finished = true;
            c->app->markBottomDirty(2);
        }), ctx);

    g_signal_connect(download, "failed",
        G_CALLBACK(+[](WebKitDownload*, GError* err, gpointer ud) {
            auto* c = static_cast<DlCtx*>(ud);
            c->item->failed = true;
            c->app->markBottomDirty(2);
            std::fprintf(stderr, "[download] Failed: %s\n", err ? err->message : "unknown");
        }), ctx);
}

static WebTab* FindTabByView(AppState* app, WebKitWebView* view) {
    for (WebTab* t : app->tabs) {
        if (t->webView == view) return t;
    }
    return nullptr;
}

static void OnUriChanged(WebKitWebView* view, GParamSpec*, gpointer userData) {
    auto* app = static_cast<AppState*>(userData);
    WebTab* t = FindTabByView(app, view);
    if (!t) return;
    const gchar* uri = webkit_web_view_get_uri(view);
    if (uri) {
        std::string u(uri);
        if (t->readerModeActive) {
            if (u == "about:blank" || u == t->readerOrigUrl) return;
            t->readerModeActive = false;
            t->readerOrigUrl.clear();
        }
        std::string prevDom = ExtractDomain(t->url);
        t->url = u;
        if (ExtractDomain(t->url) != prevDom) t->hasSiteColor = false;
        if (t == app->currentTab()) app->syncUrlBuf();
        app->saveSession();
    }
}

static void OnTitleChanged(WebKitWebView* view, GParamSpec*, gpointer userData) {
    auto* app = static_cast<AppState*>(userData);
    WebTab* t = FindTabByView(app, view);
    if (!t) return;
    const gchar* title = webkit_web_view_get_title(view);
    if (title && title[0] != '\0') {
        t->title = title;
        app->markBottomDirty(2);
    }
}

static void OnProgressChanged(WebKitWebView* view, GParamSpec*, gpointer userData) {
    auto* app = static_cast<AppState*>(userData);
    WebTab* t = FindTabByView(app, view);
    if (!t || t->is_hibernated) return;
    double prev = t->loadProgress;
    t->loadProgress = webkit_web_view_get_estimated_load_progress(view);
    if (std::abs(t->loadProgress - prev) >= 0.04 || t->loadProgress >= 1.0) {
        app->markBottomDirty(1);
    }
}

static void OnLoadFailed(WebKitWebView* view, WebKitLoadEvent, gchar* failingUri, GError* error, gpointer userData) {
    auto* app = static_cast<AppState*>(userData);
    WebTab* t = app ? FindTabByView(app, view) : nullptr;
    if (t && t->is_hibernated) return;
    if (t && t->intentionalRecycle) return;
    if (t && t->showStartPage && t->startPageLoading) {
        t->startPageLoading = false;
        t->loading = false;
        app->showTopToast(Tr(app->lang, "Falha ao carregar página", "Failed to load page", "Error al cargar la página", "Ошибка загрузки страницы", "Échec du chargement", "Laden fehlgeschlagen"), 2200);
    }
    if (app) app->markBottomDirty(2);
    std::fprintf(stderr, "[wpe] Load failed for %s: %s\n",
                 failingUri ? failingUri : "(null)",
                 error ? error->message : "(unknown)");
    std::fflush(stderr);
}

static void OnWebProcessTerminated(WebKitWebView* view, WebKitWebProcessTerminationReason reason, gpointer userData) {
    auto* app = static_cast<AppState*>(userData);
    WebTab* t = app ? FindTabByView(app, view) : nullptr;
    if (t && t->is_hibernated) return;
    // The old WPEWebProcess is already dead, so clear any held DMA-BUF/EGL frame pointers without posting Wayland events to dead wl_resources!
    if (app && t) app->detachTabFramesBeforeProcessReset(t, false);
    if (t && t->intentionalRecycle) {
        t->intentionalRecycle = false;
        return;
    }
    uint32_t now = SDL_GetTicks();
    std::fprintf(stderr, "[wpe] WebProcess terminated! reason=%d\n", static_cast<int>(reason));
    LogMemoryTelemetry("WebProcessTerminated", t ? t->url : "");
    if (app && app->useEgl && t && t->framesReceived == 0) {
        std::fprintf(stderr, "[wpe] HW EGL WebProcess exited before first frame — falling back to SHM software mode.\n");
        std::fflush(stderr);
        app->useEgl = false;
        setenv("BANANA_USE_HW_GPU", "0", 1);
        setenv("WEBKIT_GST_DMABUF_SINK_ENABLED", "0", 1);
        t->crashCount = 0;
        t->state = TabLifecycleState::STARTING;
        webkit_web_view_reload(view);
        return;
    }
    if (t) {
        if (now - t->lastCrashMs > 90000) t->crashCount = 0;
        t->lastCrashMs = now;
        t->crashCount++;
        if (t->crashCount >= 2) {
            t->loading = false;
            t->startPageLoading = false;
            t->showStartPage = false;
            t->state = TabLifecycleState::ERROR;
            if (app) {
                app->markTopDirty(3);
                app->markBottomDirty(3);
            }
            std::fprintf(stderr, "[wpe] Crash-loop guard triggered (%d crashes in 90s) — entered local ERROR screen.\n", t->crashCount);
            std::fflush(stderr);
            return;
        }
        t->state = TabLifecycleState::STARTING;
    }
    if (app) app->markBottomDirty(2);
    webkit_web_view_reload(view);
}

static void OnLoadChanged(WebKitWebView* view, WebKitLoadEvent event, gpointer userData) {
    auto* app = static_cast<AppState*>(userData);
    WebTab* t = FindTabByView(app, view);
    if (!t || t->is_hibernated) return;
    if (event == WEBKIT_LOAD_STARTED || event == WEBKIT_LOAD_COMMITTED || event == WEBKIT_LOAD_FINISHED) {
        std::lock_guard<std::mutex> lk(g_dmabufMtx);
        t->blockOldProcessCommits = false;
    }
    t->loading = (event != WEBKIT_LOAD_FINISHED);
    if (event == WEBKIT_LOAD_COMMITTED || event == WEBKIT_LOAD_FINISHED) {
        t->intentionalRecycle = false;
        app->applyVideoAspectToView(view);
    }
    if (event == WEBKIT_LOAD_FINISHED) {
        t->loadFinished = true;
        t->loadProgress = 1.0;
        if (t->showStartPage && t->startPageLoading) {
            t->startPageFinishAtMs = SDL_GetTicks() + 160;
        }
        app->requestFavicon(t->url);
        app->recordHistory(t->title, t->url);
        if (t->pendingAutoReader && !t->readerModeActive && !t->showStartPage) {
            t->pendingAutoReader = false;
            app->activateReaderMode(t, true);
        }
    }
    MarkUserActivity(*app);
    app->markBottomDirty(2);
    std::fprintf(stderr, "[wpe] Load event %d for %s\n", static_cast<int>(event), t->url.c_str());
    char evTag[32];
    std::snprintf(evTag, sizeof(evTag), "LoadEvent_%d", static_cast<int>(event));
    LogMemoryTelemetry(evTag, t->url);
}

// -------------------- BANANA OS NATIVE PIXEL THEME & WIDGETS --------------------
struct BananaPalette {
    ImVec4 screenBg;
    ImVec4 screenBand;
    ImVec4 screenFrame;
    ImVec4 dither;
    ImVec4 panelBand;
    ImVec4 panelBody;
    ImVec4 panelLow;
    ImVec4 keyBand;
    ImVec4 keyBody;
    ImVec4 keyLow;
    ImVec4 edge;
    ImVec4 ink;
    ImVec4 muted;
    ImVec4 kbdBg;
    ImVec4 kbdInk;
    ImVec4 shadow;
};

static ImVec4 MixColor(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}

static bool ParseCssColorToVec4(const std::string& raw, ImVec4& out) {
    std::string s;
    s.reserve(raw.size());
    for (char c : raw) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    if (s.empty()) return false;
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        return -1;
    };
    int r = -1, g = -1, b = -1;
    float a = 1.0f;
    if (s[0] == '#') {
        if (s.size() == 4) {
            int h0 = hexVal(s[1]), h1 = hexVal(s[2]), h2 = hexVal(s[3]);
            if (h0 >= 0 && h1 >= 0 && h2 >= 0) { r = h0 * 17; g = h1 * 17; b = h2 * 17; }
        } else if (s.size() >= 7) {
            int r0 = hexVal(s[1]), r1 = hexVal(s[2]);
            int g0 = hexVal(s[3]), g1 = hexVal(s[4]);
            int b0 = hexVal(s[5]), b1 = hexVal(s[6]);
            if (r0 >= 0 && r1 >= 0 && g0 >= 0 && g1 >= 0 && b0 >= 0 && b1 >= 0) {
                r = r0 * 16 + r1; g = g0 * 16 + g1; b = b0 * 16 + b1;
            }
        }
    } else if (s.rfind("rgb", 0) == 0) {
        auto lp = s.find('('), rp = s.find(')');
        if (lp != std::string::npos && rp != std::string::npos && rp > lp + 1) {
            std::string inner = s.substr(lp + 1, rp - lp - 1);
            int vals[3] = {-1, -1, -1};
            size_t pos = 0;
            for (int i = 0; i < 3; ++i) {
                size_t comma = inner.find(',', pos);
                std::string tok = (comma == std::string::npos) ? inner.substr(pos) : inner.substr(pos, comma - pos);
                if (tok.empty()) break;
                vals[i] = std::clamp(std::atoi(tok.c_str()), 0, 255);
                if (comma == std::string::npos) break;
                pos = comma + 1;
            }
            if (s.rfind("rgba", 0) == 0) {
                size_t c3 = inner.find(',', pos);
                std::string atok = (c3 == std::string::npos) ? inner.substr(pos) : inner.substr(c3 + 1);
                if (!atok.empty()) a = std::clamp(static_cast<float>(std::atof(atok.c_str())), 0.0f, 1.0f);
            }
            if (vals[0] >= 0 && vals[1] >= 0 && vals[2] >= 0 && a >= 0.25f) {
                r = vals[0]; g = vals[1]; b = vals[2];
            }
        }
    }
    if (r < 0 || g < 0 || b < 0) return false;
    // Reject pure white / pure black neutral page backgrounds so we fall back to vibrant brand/favicon color
    int mx = std::max({r, g, b});
    int mn = std::min({r, g, b});
    int sat = mx - mn;
    if ((mn > 232 && sat < 14) || (mx < 24 && sat < 10)) return false;
    out = ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, 1.0f);
    return true;
}

ImVec4 GetBookmarkCardColor(AppState& app, const std::string& url);

struct ActiveAccent {
    ImVec4 color;
    ImVec4 textOnAccent;
};

static ActiveAccent GetActiveAccent(AppState& app) {
    const auto& base = kAccents[std::clamp(app.accentIdx, 0, kAccentCount - 1)];
    if (!app.adaptiveSiteColor || app.tabs.empty()) {
        return {base.color, base.textOnAccent};
    }
    WebTab* t = app.currentTab();
    if (!t || t->showStartPage || t->url.empty()) {
        return {base.color, base.textOnAccent};
    }
    ImVec4 c = t->hasSiteColor ? t->siteColor : GetBookmarkCardColor(app, t->url);
    float lum = 0.299f * c.x + 0.587f * c.y + 0.114f * c.z;
    if (lum < 0.16f) c = MixColor(c, ImVec4(0.45f, 0.52f, 0.68f, 1.0f), 0.35f);
    else if (lum > 0.84f) c = MixColor(c, ImVec4(0.15f, 0.18f, 0.24f, 1.0f), 0.28f);
    lum = 0.299f * c.x + 0.587f * c.y + 0.114f * c.z;
    ImVec4 txt = (lum > 0.62f) ? ImVec4(0.09f, 0.09f, 0.11f, 1.0f) : ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
    return {c, txt};
}

static BananaPalette GetBaseBananaPalette(ThemeMode theme) {
    if (theme == ThemeMode::Light) {
        // 3DS Home Menu Light aesthetic: soft warm-neutral canvas, crisp off-white pills/cards, subtle borders
        return {
            ImVec4(0.925f, 0.933f, 0.949f, 1.0f), // screenBg (#eceef2)
            ImVec4(0.980f, 0.984f, 0.992f, 1.0f), // screenBand
            ImVec4(0.810f, 0.825f, 0.850f, 1.0f), // screenFrame
            ImVec4(0.18f, 0.22f, 0.26f, 0.04f),   // dither
            ImVec4(0.992f, 0.994f, 0.998f, 1.0f), // panelBand
            ImVec4(0.957f, 0.961f, 0.969f, 1.0f), // panelBody (#f4f5f7)
            ImVec4(0.885f, 0.895f, 0.915f, 1.0f), // panelLow
            ImVec4(1.000f, 1.000f, 1.000f, 1.0f), // keyBand
            ImVec4(0.945f, 0.953f, 0.965f, 1.0f), // keyBody
            ImVec4(0.855f, 0.870f, 0.894f, 1.0f), // keyLow
            ImVec4(0.745f, 0.765f, 0.796f, 1.0f), // edge (soft 3DS hairline #bec3cb)
            ImVec4(0.165f, 0.180f, 0.204f, 1.0f), // ink (#2a2e34)
            ImVec4(0.420f, 0.447f, 0.490f, 1.0f), // muted (#6b727d)
            ImVec4(0.200f, 0.216f, 0.247f, 1.0f), // kbdBg (#33373f)
            ImVec4(0.980f, 0.984f, 0.992f, 1.0f), // kbdInk
            ImVec4(0.08f, 0.10f, 0.14f, 0.16f)    // shadow (soft 3DS drop shadow)
        };
    }
    // 3DS Home Menu Dark aesthetic: clean charcoal slate canvas, elevated rounded pills/cards, soft hairline border
    return {
        ImVec4(0.098f, 0.102f, 0.122f, 1.0f), // screenBg (#191a1f)
        ImVec4(0.175f, 0.180f, 0.212f, 1.0f), // screenBand
        ImVec4(0.055f, 0.058f, 0.072f, 1.0f), // screenFrame
        ImVec4(1.00f, 1.00f, 1.00f, 0.04f),   // dither
        ImVec4(0.216f, 0.224f, 0.263f, 1.0f), // panelBand
        ImVec4(0.153f, 0.157f, 0.188f, 1.0f), // panelBody (#272830)
        ImVec4(0.106f, 0.110f, 0.133f, 1.0f), // panelLow
        ImVec4(0.245f, 0.253f, 0.296f, 1.0f), // keyBand
        ImVec4(0.180f, 0.186f, 0.222f, 1.0f), // keyBody
        ImVec4(0.120f, 0.124f, 0.150f, 1.0f), // keyLow
        ImVec4(0.320f, 0.335f, 0.385f, 0.78f), // edge (subtle dark hairline)
        ImVec4(0.945f, 0.949f, 0.961f, 1.0f), // ink (#f1f2f5)
        ImVec4(0.635f, 0.651f, 0.690f, 1.0f), // muted (#a2a6b0)
        ImVec4(0.945f, 0.949f, 0.961f, 1.0f), // kbdBg
        ImVec4(0.098f, 0.102f, 0.122f, 1.0f), // kbdInk
        ImVec4(0.00f, 0.00f, 0.00f, 0.34f)    // shadow
    };
}

// Dia-Browser-style adaptive tint: smoothly blends the bottom deck backdrop, panels & keycaps with the active site's color!
static BananaPalette GetEffectivePalette(AppState& app) {
    BananaPalette pal = GetBaseBananaPalette(app.theme);
    if (!app.adaptiveSiteColor || app.tabs.empty() || app.mode == DeckMode::Settings) {
        return pal;
    }
    WebTab* t = app.currentTab();
    if (!t || t->showStartPage || t->url.empty()) {
        return pal;
    }
    ImVec4 sc = GetActiveAccent(app).color;
    const bool dark = app.isDarkUi();
    pal.screenBg    = MixColor(pal.screenBg,    sc, dark ? 0.22f : 0.16f);
    pal.screenBand  = MixColor(pal.screenBand,  sc, dark ? 0.34f : 0.24f);
    pal.screenFrame = MixColor(pal.screenFrame, sc, dark ? 0.30f : 0.26f);
    pal.panelBody   = MixColor(pal.panelBody,   sc, dark ? 0.24f : 0.18f);
    pal.panelBand   = MixColor(pal.panelBand,   sc, dark ? 0.30f : 0.20f);
    pal.panelLow    = MixColor(pal.panelLow,    sc, dark ? 0.20f : 0.18f);
    pal.keyBody     = MixColor(pal.keyBody,     sc, dark ? 0.16f : 0.12f);
    pal.keyBand     = MixColor(pal.keyBand,     sc, dark ? 0.20f : 0.10f);
    pal.keyLow      = MixColor(pal.keyLow,      sc, dark ? 0.14f : 0.14f);
    return pal;
}

// Draws 3DS Home Menu style smooth rounded card/pill with soft drop shadow & subtle 1px hairline border
static void DrawBananaBox(ImDrawList* dl, ImVec2 pMin, ImVec2 pMax, float rounding,
                          const ImVec4& bandCol, const ImVec4& bodyCol, const ImVec4& lowCol,
                          const ImVec4& edgeCol, const ImVec4& shadowCol, float borderThick = 1.2f) {
    float w = pMax.x - pMin.x;
    float h = pMax.y - pMin.y;
    if (w <= 2.0f || h <= 2.0f) return;
    float r = std::min(rounding, std::min(w, h) * 0.5f);

    if (shadowCol.w > 0.01f) {
        ImVec4 sSoft(shadowCol.x, shadowCol.y, shadowCol.z, shadowCol.w * 0.55f);
        dl->AddRectFilled(
            ImVec2(pMin.x + Sx(0.5f), pMin.y + Sx(2.0f)),
            ImVec2(pMax.x + Sx(0.5f), pMax.y + Sx(3.8f)),
            ImGui::ColorConvertFloat4ToU32(sSoft), r
        );
        dl->AddRectFilled(
            ImVec2(pMin.x, pMin.y + Sx(1.2f)),
            ImVec2(pMax.x, pMax.y + Sx(2.2f)),
            ImGui::ColorConvertFloat4ToU32(shadowCol), r
        );
    }

    // Smooth body + subtle inner top sheen (no harsh stepped pixel bands)
    dl->AddRectFilled(pMin, pMax, ImGui::ColorConvertFloat4ToU32(bodyCol), r);
    ImVec4 sheen(bandCol.x, bandCol.y, bandCol.z, 0.35f);
    if (h > Sx(14.0f) && w > Sx(8.0f)) {
        dl->AddRectFilled(
            ImVec2(pMin.x + Sx(1.5f), pMin.y + Sx(1.2f)),
            ImVec2(pMax.x - Sx(1.5f), pMin.y + std::min(h * 0.45f, Sx(10.0f))),
            ImGui::ColorConvertFloat4ToU32(sheen), std::max(1.0f, r - Sx(1.0f)), ImDrawFlags_RoundCornersTop
        );
    }
    (void)lowCol;

    float t = std::clamp(borderThick * 0.62f, 1.0f, 1.5f);
    dl->AddRect(pMin, pMax, ImGui::ColorConvertFloat4ToU32(edgeCol), r, 0, Sx(t));
}

static void DrawBananaScreenBackdrop(ImDrawList* dl, ImVec2 origin, ImVec2 size, const BananaPalette& pal) {
    ImVec2 pMax(origin.x + size.x, origin.y + size.y);
    dl->AddRectFilled(origin, pMax, ImGui::ColorConvertFloat4ToU32(pal.screenBg));
    // Top screenBand highlight + subtle 3px BananaOS screenFrame border
    dl->AddRectFilled(origin, ImVec2(pMax.x, origin.y + Sx(5.0f)), ImGui::ColorConvertFloat4ToU32(pal.screenBand));
    dl->AddRect(origin, pMax, ImGui::ColorConvertFloat4ToU32(pal.screenFrame), 0.0f, 0, Sx(3.0f));
}

void ApplyBananaTheme(ThemeMode theme, int accentIdx) {
    accentIdx = std::clamp(accentIdx, 0, kAccentCount - 1);
    const ImVec4& accent = kAccents[accentIdx].color;
    const BananaPalette pal = GetBaseBananaPalette(theme);

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f;
    style.ChildRounding = Sx(14.0f);
    style.FrameRounding = Sx(12.0f);
    style.GrabRounding = Sx(10.0f);
    style.ScrollbarRounding = Sx(8.0f);
    style.ScrollbarSize = Sx(6.0f);
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 0.0f;
    style.FrameBorderSize = 1.0f;
    style.WindowPadding = ImVec2(Sx(14.0f), Sx(10.0f));
    style.ItemSpacing = ImVec2(Sx(7.0f), Sx(7.0f));
    style.FramePadding = ImVec2(Sx(12.0f), Sx(7.0f));

    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg]             = pal.screenBg;
    c[ImGuiCol_ChildBg]              = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_FrameBg]              = pal.panelBody;
    c[ImGuiCol_FrameBgHovered]       = pal.keyBody;
    c[ImGuiCol_FrameBgActive]        = pal.keyBand;
    c[ImGuiCol_Button]               = pal.keyBody;
    c[ImGuiCol_ButtonHovered]        = pal.keyBand;
    c[ImGuiCol_ButtonActive]         = accent;
    c[ImGuiCol_Border]               = pal.edge;
    c[ImGuiCol_Text]                 = pal.ink;
    c[ImGuiCol_TextDisabled]         = pal.muted;
    c[ImGuiCol_Separator]            = ImVec4(pal.edge.x, pal.edge.y, pal.edge.z, 0.25f);
    c[ImGuiCol_ScrollbarBg]          = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_ScrollbarGrab]        = ImVec4(pal.muted.x, pal.muted.y, pal.muted.z, 0.45f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(pal.ink.x, pal.ink.y, pal.ink.z, 0.55f);
    c[ImGuiCol_ScrollbarGrabActive]  = accent;
    c[ImGuiCol_PlotHistogram]        = accent;
}

enum class BtnStyle { Secondary, Primary, Danger, Success, SpecialKey };

static void DrawLiquidGlassRect(ImDrawList* dl, ImVec2 pMin, ImVec2 pMax, float rounding,
                                const ImVec4& baseCol, bool dark, bool colored, bool isGlass,
                                const ImVec4* customRim = nullptr) {
    (void)isGlass;
    ImVec4 band = MixColor(baseCol, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), colored ? 0.24f : (dark ? 0.16f : 0.45f));
    ImVec4 low  = MixColor(baseCol, ImVec4(0.0f, 0.0f, 0.0f, 1.0f), colored ? 0.30f : (dark ? 0.38f : 0.16f));
    ImVec4 edge = customRim ? *customRim : (dark ? ImVec4(0.86f, 0.84f, 0.78f, 1.0f) : ImVec4(0.15f, 0.18f, 0.20f, 1.0f));
    ImVec4 shad = dark ? ImVec4(0.0f, 0.0f, 0.0f, 0.35f) : ImVec4(0.10f, 0.13f, 0.16f, 0.16f);
    DrawBananaBox(dl, pMin, pMax, rounding, band, baseCol, low, edge, shad, 1.8f);
}

// -------------------- CRISP VECTOR ICONS --------------------
static void DrawGearIcon(ImDrawList* dl, ImVec2 c, float r, ImU32 col) {
    constexpr float kPi = 3.14159265f;
    const int teeth = 8;
    float innerR = r * 0.66f;
    float toothW = r * 0.34f;
    for (int i = 0; i < teeth; ++i) {
        float ang = i * (2.0f * kPi / teeth);
        float ca = std::cos(ang), sa = std::sin(ang);
        dl->AddLine(
            ImVec2(c.x + ca * (innerR - 0.5f), c.y + sa * (innerR - 0.5f)),
            ImVec2(c.x + ca * r, c.y + sa * r),
            col, toothW
        );
    }
    dl->AddCircle(c, r * 0.54f, col, 22, r * 0.34f);
}

bool DrawGlassButton(AppState& app, const char* label, ImVec2 size, BtnStyle bstyle = BtnStyle::Secondary, bool allowRepeat = false) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ActiveAccent acc = GetActiveAccent(app);
    const BananaPalette pal = GetEffectivePalette(app);

    if (allowRepeat) ImGui::PushButtonRepeat(true);
    bool clicked = ImGui::InvisibleButton(label, size);
    bool held = ImGui::IsItemActive();
    bool hovered = ImGui::IsItemHovered();
    if (allowRepeat) ImGui::PopButtonRepeat();

    ImVec2 pMax(p.x + size.x, p.y + size.y);
    float rounding = std::min(Sx(12.0f), std::min(size.x, size.y) * 0.48f);

    ImVec4 bandCol, bodyCol, lowCol;
    ImVec4 txtCol = pal.ink;
    if (bstyle == BtnStyle::Primary) {
        bodyCol = acc.color;
        bandCol = MixColor(acc.color, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.24f);
        lowCol  = MixColor(acc.color, ImVec4(0.0f, 0.0f, 0.0f, 1.0f), 0.32f);
        txtCol  = acc.textOnAccent;
    } else if (bstyle == BtnStyle::Danger) {
        bodyCol = ImVec4(0.78f, 0.20f, 0.23f, 1.0f);
        bandCol = MixColor(bodyCol, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.24f);
        lowCol  = MixColor(bodyCol, ImVec4(0.0f, 0.0f, 0.0f, 1.0f), 0.32f);
        txtCol  = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
    } else if (bstyle == BtnStyle::Success) {
        bodyCol = ImVec4(0.18f, 0.48f, 0.21f, 1.0f);
        bandCol = MixColor(bodyCol, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.24f);
        lowCol  = MixColor(bodyCol, ImVec4(0.0f, 0.0f, 0.0f, 1.0f), 0.32f);
        txtCol  = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
    } else if (bstyle == BtnStyle::SpecialKey) {
        bodyCol = pal.panelBody;
        bandCol = pal.panelBand;
        lowCol  = pal.panelLow;
    } else {
        bodyCol = pal.keyBody;
        bandCol = pal.keyBand;
        lowCol  = pal.keyLow;
    }

    if (held) {
        bodyCol = MixColor(bodyCol, ImVec4(0.0f, 0.0f, 0.0f, 1.0f), 0.14f);
        std::swap(bandCol, lowCol);
    } else if (hovered) {
        bodyCol = MixColor(bodyCol, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.04f);
    }

    DrawBananaBox(dl, p, pMax, rounding, bandCol, bodyCol, lowCol, pal.edge, pal.shadow, 2.0f);

    const char* textEnd = ImGui::FindRenderedTextEnd(label);
    if (textEnd > label) {
        ImVec2 ts = ImGui::CalcTextSize(label, textEnd);
        ImVec2 tp(p.x + (size.x - ts.x) * 0.5f, p.y + (size.y - ts.y) * 0.5f - Sx(0.5f));
        dl->AddText(tp, ImGui::ColorConvertFloat4ToU32(txtCol), label, textEnd);
    }
    return clicked;
}

// Authentic BananaOS bottom button-hint chip (e.g. [B] Back, [A] Change, [START] Done — also tappable by touch!)
static bool DrawBananaHintChip(AppState& app, const char* id, const char* badge, const char* text, float h, bool highlighted = false) {
    const BananaPalette pal = GetEffectivePalette(app);
    const ActiveAccent acc = GetActiveAccent(app);
    ImFont* fB = app.fontBold ? app.fontBold : ImGui::GetFont();
    ImFont* fR = app.fontRegular ? app.fontRegular : ImGui::GetFont();
    float badgeFontSz = Sx(13.5f);
    float textFontSz = Sx(15.5f);
    ImVec2 bSz = fB->CalcTextSizeA(badgeFontSz, FLT_MAX, 0.0f, badge);
    ImVec2 tSz = (text && text[0]) ? fR->CalcTextSizeA(textFontSz, FLT_MAX, 0.0f, text) : ImVec2(0, 0);
    float badgePadX = Sx(6.0f);
    float badgeW = std::max(Sx(22.0f), bSz.x + badgePadX * 2.0f);
    float badgeH = Sx(20.0f);
    float totalW = Sx(8.0f) + badgeW + ((text && text[0]) ? (Sx(7.0f) + tSz.x + Sx(10.0f)) : Sx(8.0f));

    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    bool clicked = ImGui::InvisibleButton(id, ImVec2(totalW, h));
    bool held = ImGui::IsItemActive();

    ImVec4 body = highlighted ? acc.color : pal.keyBody;
    ImVec4 band = highlighted ? MixColor(acc.color, ImVec4(1, 1, 1, 1), 0.24f) : pal.keyBand;
    ImVec4 low  = highlighted ? MixColor(acc.color, ImVec4(0, 0, 0, 1), 0.32f) : pal.keyLow;
    if (held) std::swap(band, low);

    DrawBananaBox(dl, p, ImVec2(p.x + totalW, p.y + h), h * 0.5f, band, body, low, pal.edge, pal.shadow, 1.4f);

    ImVec2 bMin(p.x + Sx(8.0f), p.y + (h - badgeH) * 0.5f);
    ImVec2 bMax(bMin.x + badgeW, bMin.y + badgeH);
    dl->AddRectFilled(bMin, bMax, ImGui::ColorConvertFloat4ToU32(pal.kbdBg), badgeH * 0.5f);
    dl->AddText(fB, badgeFontSz,
                ImVec2(bMin.x + (badgeW - bSz.x) * 0.5f, bMin.y + (badgeH - bSz.y) * 0.5f),
                ImGui::ColorConvertFloat4ToU32(pal.kbdInk), badge);

    if (text && text[0]) {
        ImVec4 lblCol = highlighted ? acc.textOnAccent : pal.ink;
        dl->AddText(fR, textFontSz,
                    ImVec2(bMax.x + Sx(7.0f), p.y + (h - tSz.y) * 0.5f - Sx(0.5f)),
                    ImGui::ColorConvertFloat4ToU32(lblCol), text);
    }
    return clicked;
}

void DrawBatteryIcon(ImDrawList* dl, ImVec2 pos, float w, float h, int pct, bool charging, bool isDark) {
    float nubW = Sx(2.5f);
    float bodyW = w - nubW - Sx(1.0f);
    ImU32 stroke = isDark ? IM_COL32(220, 220, 228, 220) : IM_COL32(40, 40, 50, 220);

    // Battery shell + positive terminal nub
    dl->AddRect(pos, ImVec2(pos.x + bodyW, pos.y + h), stroke, Sx(2.5f), 0, 1.3f);
    float nubH = h * 0.46f;
    float nubY = pos.y + (h - nubH) * 0.5f;
    dl->AddRectFilled(ImVec2(pos.x + bodyW + Sx(0.5f), nubY),
                      ImVec2(pos.x + bodyW + Sx(0.5f) + nubW, nubY + nubH),
                      stroke, Sx(1.0f));

    // Inner fill bar
    float pad = Sx(2.0f);
    float maxFillW = std::max(0.0f, bodyW - pad * 2.0f);
    float frac = (pct >= 0) ? std::clamp(pct / 100.0f, 0.05f, 1.0f) : 0.0f;
    ImU32 fillCol = IM_COL32(66, 205, 114, 255); // healthy green
    if (charging) {
        fillCol = IM_COL32(74, 222, 128, 255);
    } else if (pct >= 0 && pct <= 20) {
        fillCol = IM_COL32(239, 68, 68, 255); // low red
    } else if (pct >= 0 && pct <= 40) {
        fillCol = IM_COL32(245, 185, 36, 255); // medium amber
    }

    if (frac > 0.0f) {
        dl->AddRectFilled(ImVec2(pos.x + pad, pos.y + pad),
                          ImVec2(pos.x + pad + maxFillW * frac, pos.y + h - pad),
                          fillCol, Sx(1.2f));
    }

    // Tiny white lightning mark if charging
    if (charging) {
        float cx = pos.x + bodyW * 0.5f;
        float cy = pos.y + h * 0.5f;
        dl->AddLine(ImVec2(cx + Sx(1.5f), cy - Sx(3.0f)), ImVec2(cx - Sx(1.2f), cy + Sx(0.3f)), IM_COL32(15, 15, 18, 255), 1.5f);
        dl->AddLine(ImVec2(cx - Sx(1.2f), cy + Sx(0.3f)), ImVec2(cx + Sx(1.2f), cy - Sx(0.2f)), IM_COL32(15, 15, 18, 255), 1.5f);
        dl->AddLine(ImVec2(cx + Sx(1.2f), cy - Sx(0.2f)), ImVec2(cx - Sx(1.5f), cy + Sx(3.0f)), IM_COL32(15, 15, 18, 255), 1.5f);
    }
}

void DrawFaviconAt(AppState& app, ImDrawList* dl, const std::string& url, ImVec2 pos, float size) {
    if (url.empty()) {
        const ActiveAccent acc = GetActiveAccent(app);
        dl->AddRectFilled(pos, ImVec2(pos.x + size, pos.y + size),
                          ImGui::ColorConvertFloat4ToU32(acc.color), Sx(5.0f));
        const char* glyph = "★";
        ImVec2 ts = ImGui::CalcTextSize(glyph);
        dl->AddText(ImVec2(pos.x + (size - ts.x) * 0.5f, pos.y + (size - ts.y) * 0.5f),
                    ImGui::ColorConvertFloat4ToU32(acc.textOnAccent), glyph);
        return;
    }
    std::string dom = ExtractDomain(url);
    auto it = app.favicons.find(dom);
    if (it != app.favicons.end() && it->second.texId != 0) {
        dl->AddImage(static_cast<ImTextureID>(it->second.texId),
                     pos, ImVec2(pos.x + size, pos.y + size));
        return;
    }

    uint32_t h = 2166136261u;
    for (char c : dom) h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
    static const ImU32 kPalette[] = {
        IM_COL32(59, 130, 246, 255),
        IM_COL32(239, 68, 68, 255),
        IM_COL32(34, 197, 94, 255),
        IM_COL32(168, 85, 247, 255),
        IM_COL32(245, 158, 11, 255),
        IM_COL32(20, 184, 166, 255)
    };
    ImU32 bg = kPalette[h % 6];
    dl->AddRectFilled(pos, ImVec2(pos.x + size, pos.y + size), bg, Sx(5.0f));

    char initial[2] = {'W', '\0'};
    std::string clean = dom;
    if (clean.rfind("www.", 0) == 0) clean = clean.substr(4);
    else if (clean.rfind("m.", 0) == 0) clean = clean.substr(2);
    else if (clean.rfind("lite.", 0) == 0) clean = clean.substr(5);
    if (!clean.empty()) initial[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(clean[0])));

    ImVec2 ts = ImGui::CalcTextSize(initial);
    dl->AddText(ImVec2(pos.x + (size - ts.x) * 0.5f, pos.y + (size - ts.y) * 0.5f),
                IM_COL32(255, 255, 255, 255), initial);
}

void DrawAvatarCircle(AppState& app, ImDrawList* dl, ImVec2 center, float radius) {
    const auto& acc = kAccents[app.accentIdx];
    const bool dark = app.isDarkUi();
    ImVec2 pMin(center.x - radius, center.y - radius);
    ImVec2 pMax(center.x + radius, center.y + radius);

    if (app.avatarTexId != 0) {
        dl->AddImageRounded(
            static_cast<ImTextureID>(app.avatarTexId),
            pMin, pMax, ImVec2(0, 0), ImVec2(1, 1),
            IM_COL32(255, 255, 255, 255), radius
        );
        ImU32 rim = dark ? IM_COL32(255, 255, 255, 65) : IM_COL32(0, 0, 0, 45);
        dl->AddCircle(center, radius, rim, 32, Sx(1.5f));
        return;
    }

    // Soft placeholder circle (subtle gradient + user initial if nickname is set)
    ImU32 fillCol = !app.userName.empty()
                        ? ImGui::ColorConvertFloat4ToU32(MixColor(acc.color, dark ? ImVec4(0.16f, 0.16f, 0.19f, 1.0f) : ImVec4(0.92f, 0.92f, 0.95f, 1.0f), 0.35f))
                        : (dark ? IM_COL32(210, 212, 220, 235) : IM_COL32(218, 220, 226, 255));
    dl->AddCircleFilled(center, radius, fillCol, 32);
    ImU32 rim = dark ? IM_COL32(255, 255, 255, 50) : IM_COL32(0, 0, 0, 32);
    dl->AddCircle(center, radius, rim, 32, Sx(1.2f));

    if (!app.userName.empty()) {
        // Extract first visible ASCII/UTF-8 char for clean initial
        std::string init;
        unsigned char b0 = static_cast<unsigned char>(app.userName[0]);
        if (b0 < 0x80) {
            init.push_back(static_cast<char>(std::toupper(b0)));
        } else {
            size_t len = (b0 >= 0xF0) ? 4 : (b0 >= 0xE0 ? 3 : 2);
            init = app.userName.substr(0, std::min(len, app.userName.size()));
        }
        ImFont* fnt = app.fontBold ? app.fontBold : ImGui::GetFont();
        float fsize = radius * 0.95f;
        ImVec2 ts = fnt->CalcTextSizeA(fsize, FLT_MAX, 0.0f, init.c_str());
        dl->AddText(fnt, fsize, ImVec2(center.x - ts.x * 0.5f, center.y - ts.y * 0.5f),
                    ImGui::ColorConvertFloat4ToU32(acc.textOnAccent), init.c_str());
    }
}

ImVec4 GetBookmarkCardColor(AppState& app, const std::string& url) {
    std::string dom = ExtractDomain(url);
    for (char& c : dom) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    auto has = [&](const char* needle) { return dom.find(needle) != std::string::npos; };
    if (has("discord"))           return ImVec4(0.345f, 0.396f, 0.949f, 1.0f); // #5865F2
    if (has("telegram"))          return ImVec4(0.141f, 0.631f, 0.871f, 1.0f); // #24A1DE
    if (has("youtube") || has("youtu.be")) return ImVec4(0.898f, 0.086f, 0.086f, 1.0f); // #E51616
    if (has("reddit"))            return ImVec4(1.000f, 0.271f, 0.000f, 1.0f); // #FF4500
    if (has("mail.google") || has("gmail")) return ImVec4(0.851f, 0.188f, 0.145f, 1.0f); // #D93025
    if (has("google"))            return ImVec4(0.169f, 0.490f, 0.914f, 1.0f); // #2B7DE9
    if (has("duckduckgo"))        return ImVec4(0.871f, 0.345f, 0.200f, 1.0f); // #DE5833
    if (has("github"))            return ImVec4(0.200f, 0.235f, 0.282f, 1.0f); // #333C48
    if (has("wikipedia"))         return ImVec4(0.278f, 0.314f, 0.388f, 1.0f); // #475063
    if (has("retroachievements")) return ImVec4(0.180f, 0.380f, 0.800f, 1.0f); // #2E61CC
    if (has("twitch"))            return ImVec4(0.569f, 0.275f, 1.000f, 1.0f); // #9146FF
    if (has("whatsapp"))          return ImVec4(0.145f, 0.725f, 0.365f, 1.0f); // #25B95D
    if (has("spotify"))           return ImVec4(0.114f, 0.725f, 0.329f, 1.0f); // #1DB954
    if (has("netflix"))           return ImVec4(0.847f, 0.122f, 0.149f, 1.0f); // #D81F26
    if (has("instagram"))         return ImVec4(0.839f, 0.161f, 0.463f, 1.0f); // #D62976
    if (has("facebook"))          return ImVec4(0.094f, 0.467f, 0.949f, 1.0f); // #1877F2
    if (has("brave"))             return ImVec4(0.984f, 0.329f, 0.169f, 1.0f); // #FB542B
    if (has("x.com") || has("twitter")) return ImVec4(0.150f, 0.185f, 0.230f, 1.0f);

    // Auto-extract dominant vibrant color from cached favicon RGBA pixels if available!
    auto it = app.favicons.find(ExtractDomain(url));
    if (it != app.favicons.end() && it->second.rgba.size() == kFavSize * kFavSize * 4) {
        const auto& px = it->second.rgba;
        double sumR = 0, sumG = 0, sumB = 0, sumW = 0;
        for (size_t i = 0; i < px.size(); i += 4) {
            uint8_t r = px[i], g = px[i + 1], b = px[i + 2], a = px[i + 3];
            if (a < 140) continue;
            int mx = std::max({r, g, b});
            int mn = std::min({r, g, b});
            int sat = mx - mn;
            if (mx < 35 || (mn > 225 && sat < 20)) continue; // skip near-black / near-white bg
            double w = 0.25 + (sat / 255.0) * 2.5;
            sumR += r * w;
            sumG += g * w;
            sumB += b * w;
            sumW += w;
        }
        if (sumW > 12.0) {
            float rf = static_cast<float>(sumR / sumW) / 255.0f;
            float gf = static_cast<float>(sumG / sumW) / 255.0f;
            float bf = static_cast<float>(sumB / sumW) / 255.0f;
            // Slightly normalize luminance so card stays rich and readable with white text
            float lum = 0.299f * rf + 0.587f * gf + 0.114f * bf;
            if (lum > 0.72f) {
                float s = 0.65f / lum;
                rf *= s; gf *= s; bf *= s;
            } else if (lum < 0.22f) {
                rf = std::min(1.0f, rf + 0.12f);
                gf = std::min(1.0f, gf + 0.12f);
                bf = std::min(1.0f, bf + 0.12f);
            }
            return ImVec4(rf, gf, bf, 1.0f);
        }
    }

    // Curated vibrant fallback palette hashed by domain
    uint32_t h = 2166136261u;
    for (char c : dom) h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
    static const ImVec4 kCardPalette[] = {
        {0.231f, 0.510f, 0.965f, 1.0f}, // Cobalt
        {0.486f, 0.302f, 0.937f, 1.0f}, // Indigo Violet
        {0.078f, 0.667f, 0.596f, 1.0f}, // Teal
        {0.918f, 0.345f, 0.047f, 1.0f}, // Sunset Orange
        {0.859f, 0.153f, 0.467f, 1.0f}, // Berry Rose
        {0.133f, 0.647f, 0.369f, 1.0f}  // Emerald
    };
    return kCardPalette[h % 6];
}

void DrawStartPage(AppState& app) {
    WebTab* tab = app.currentTab();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const auto& str = S(app.lang);
    const auto& acc = kAccents[app.accentIdx];
    const bool dark = app.isDarkUi();
    const float W = static_cast<float>(g_panelW);
    const float H = static_cast<float>(g_panelH);

    // Lazily upload app icon.png texture on first draw
    if (app.appIconReadyToUpload && app.appIconRgba.size() == AppState::kAppIconSize * AppState::kAppIconSize * 4) {
        if (!app.appIconTex) glGenTextures(1, &app.appIconTex);
        glBindTexture(GL_TEXTURE_2D, app.appIconTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, AppState::kAppIconSize, AppState::kAppIconSize, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, app.appIconRgba.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        app.appIconReadyToUpload = false;
    }

    // 1. Rich ambient gradient background matching active theme + accent tint
    ImVec4 bgBase = dark ? ImVec4(0.065f, 0.070f, 0.088f, 1.0f) : ImVec4(0.955f, 0.960f, 0.978f, 1.0f);
    ImVec4 bgTopLeft = MixColor(bgBase, acc.color, dark ? 0.16f : 0.10f);
    ImVec4 bgTopRight = MixColor(bgBase, acc.color, dark ? 0.08f : 0.05f);
    ImVec4 bgBotLeft = dark ? ImVec4(0.048f, 0.052f, 0.068f, 1.0f) : ImVec4(0.925f, 0.934f, 0.960f, 1.0f);
    ImVec4 bgBotRight = MixColor(bgBotLeft, acc.color, dark ? 0.10f : 0.06f);
    dl->AddRectFilledMultiColor(
        ImVec2(0, 0), ImVec2(W, H),
        ImGui::ColorConvertFloat4ToU32(bgTopLeft),
        ImGui::ColorConvertFloat4ToU32(bgTopRight),
        ImGui::ColorConvertFloat4ToU32(bgBotRight),
        ImGui::ColorConvertFloat4ToU32(bgBotLeft)
    );

    // Subtle soft dot-grid texture (lightweight 28px spacing for crisp 60fps rendering)
    ImU32 dotCol = dark ? IM_COL32(255, 255, 255, 14) : IM_COL32(0, 0, 0, 14);
    float dotStep = Sx(28.0f);
    float dotR = std::max(0.8f, Sx(0.95f));
    for (float y = dotStep * 0.5f; y < H; y += dotStep) {
        for (float x = dotStep * 0.5f; x < W; x += dotStep) {
            dl->AddCircleFilled(ImVec2(x, y), dotR, dotCol, 4);
        }
    }

    const float marginX = Sx(34.0f);
    const float contentW = W - marginX * 2.0f;
    ImFont* fBold = app.fontBold ? app.fontBold : ImGui::GetFont();
    ImFont* fReg  = app.fontRegular ? app.fontRegular : ImGui::GetFont();
    ImU32 mainTxtCol = dark ? IM_COL32(244, 245, 252, 255) : IM_COL32(20, 22, 30, 255);
    ImU32 mutedTxtCol = dark ? IM_COL32(168, 174, 192, 255) : IM_COL32(92, 96, 112, 255);

    // 2. Balanced Header: Left App Icon + Brand | Right Greeting + Avatar
    const float hdrCenterY = Sx(38.0f);
    const float iconSzHdr = Sx(34.0f);
    float brandX = marginX;
    if (app.appIconTex) {
        ImVec2 iMin(brandX, hdrCenterY - iconSzHdr * 0.5f);
        ImVec2 iMax(iMin.x + iconSzHdr, iMin.y + iconSzHdr);
        dl->AddImage(static_cast<ImTextureID>(app.appIconTex), iMin, iMax);
        brandX = iMax.x + Sx(10.0f);
    }
    const char* engineLabel = (app.searchEngine == SearchEngine::Google) ? "Google"
                            : ((app.searchEngine == SearchEngine::Brave) ? "Brave Search"
                            : ((app.searchEngine == SearchEngine::DdgLite) ? "DuckDuckGo Lite" : "DuckDuckGo"));
    dl->AddText(fBold, Sx(17.5f), ImVec2(brandX, hdrCenterY - Sx(15.0f)), mainTxtCol, "BananaBrowser");
    dl->AddText(fReg, Sx(11.5f), ImVec2(brandX, hdrCenterY + Sx(4.0f)), mutedTxtCol, engineLabel);

    const float avatarR = Sx(18.0f);
    const ImVec2 avatarCenter(W - marginX - avatarR, hdrCenterY);
    dl->AddCircle(avatarCenter, avatarR + Sx(2.0f), ImGui::ColorConvertFloat4ToU32(acc.color), 28, Sx(2.0f));
    DrawAvatarCircle(app, dl, avatarCenter, avatarR);

    std::string greet = GetTimeGreeting(app.lang);
    std::string greetPrefix = app.userName.empty() ? greet : (greet + ", ");
    float greetSize = Sx(15.5f);
    ImVec2 prefSz = fBold->CalcTextSizeA(greetSize, FLT_MAX, 0.0f, greetPrefix.c_str());
    ImVec2 nameSz = app.userName.empty()
                        ? ImVec2(0, 0)
                        : fBold->CalcTextSizeA(greetSize, FLT_MAX, 0.0f, app.userName.c_str());
    float greetRight = avatarCenter.x - avatarR - Sx(12.0f);
    float greetX = greetRight - (prefSz.x + nameSz.x);
    float greetY = hdrCenterY - prefSz.y * 0.5f;
    dl->AddText(fBold, greetSize, ImVec2(greetX, greetY), mainTxtCol, greetPrefix.c_str());
    if (!app.userName.empty()) {
        dl->AddText(fBold, greetSize, ImVec2(greetX + prefSz.x, greetY),
                    ImGui::ColorConvertFloat4ToU32(acc.color), app.userName.c_str());
    }

    // Clamp startFocusIdx against available 3x3 cards
    const int cols = 3;
    const size_t maxCards = std::min<size_t>(app.bookmarks.size(), 9);
    if (maxCards == 0) {
        app.startFocusIdx = -1;
    } else if (app.startFocusIdx >= static_cast<int>(maxCards)) {
        app.startFocusIdx = static_cast<int>(maxCards) - 1;
    } else if (app.startFocusIdx < -1) {
        app.startFocusIdx = -1;
    }

    // 3. Sleek Search Bar + Accent IR/GO Button
    const float barY = Sx(74.0f);
    const float barH = Sx(46.0f);
    const float barR = Sx(13.0f);
    const float goW  = Sx(66.0f);
    const float goGap = Sx(10.0f);
    const float searchW = contentW - goW - goGap;

    ImVec2 sMin(marginX, barY);
    ImVec2 sMax(marginX + searchW, barY + barH);
    app.startSearchRect = {sMin.x, sMin.y, sMax.x, sMax.y};

    const bool searchFocused = (app.startFocusIdx == -1);
    dl->AddRectFilled(ImVec2(sMin.x, sMin.y + Sx(3.0f)), ImVec2(sMax.x, sMax.y + Sx(4.0f)),
                      dark ? IM_COL32(0, 0, 0, 68) : IM_COL32(0, 0, 0, 26), barR);

    ImVec4 searchBase = dark ? ImVec4(0.155f, 0.165f, 0.195f, 1.0f) : ImVec4(0.985f, 0.988f, 1.0f, 1.0f);
    DrawLiquidGlassRect(dl, sMin, sMax, barR, searchBase, dark, false, app.glassButtons);
    if (searchFocused) {
        dl->AddRect(ImVec2(sMin.x - Sx(2.0f), sMin.y - Sx(2.0f)),
                    ImVec2(sMax.x + Sx(2.0f), sMax.y + Sx(2.0f)),
                    ImGui::ColorConvertFloat4ToU32(acc.color), barR + Sx(2.0f), 0, Sx(2.6f));
    }

    // Zen loading glow animation directly inside the Start Page search bar!
    if (tab->startPageLoading || (tab->loading && tab->loadProgress > 0.01 && tab->loadProgress < 0.995)) {
        float tSec = SDL_GetTicks() * 0.001f;
        float prog = static_cast<float>(std::clamp(tab->loadProgress, 0.10, 1.0));
        float innerW = (sMax.x - sMin.x - 2.0f);
        float progW = innerW * prog;
        ImU32 colLeft  = ImGui::ColorConvertFloat4ToU32(ImVec4(acc.color.x, acc.color.y, acc.color.z, 0.10f));
        ImU32 colRight = ImGui::ColorConvertFloat4ToU32(ImVec4(acc.color.x, acc.color.y, acc.color.z, 0.44f));
        ImU32 colEdge  = ImGui::ColorConvertFloat4ToU32(ImVec4(acc.color.x, acc.color.y, acc.color.z, 0.95f));

        dl->PushClipRect(ImVec2(sMin.x + 1.0f, sMin.y + 1.0f), ImVec2(sMax.x - 1.0f, sMax.y - 1.0f), true);
        dl->AddRectFilledMultiColor(
            ImVec2(sMin.x + 1.0f, sMin.y + 1.0f),
            ImVec2(sMin.x + 1.0f + progW, sMax.y - 1.0f),
            colLeft, colRight, colRight, colLeft
        );
        float sweepPhase = std::fmod(tSec * 1.15f, 1.35f) - 0.25f;
        float sweepX = sMin.x + sweepPhase * progW;
        float sweepW = Sx(56.0f);
        ImU32 sh0 = ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, 0.0f));
        ImU32 sh1 = ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, dark ? 0.22f : 0.35f));
        dl->AddRectFilledMultiColor(ImVec2(sweepX, sMin.y + 1.0f), ImVec2(sweepX + sweepW * 0.5f, sMax.y - 1.0f), sh0, sh1, sh1, sh0);
        dl->AddRectFilledMultiColor(ImVec2(sweepX + sweepW * 0.5f, sMin.y + 1.0f), ImVec2(sweepX + sweepW, sMax.y - 1.0f), sh1, sh0, sh0, sh1);
        dl->AddRectFilled(
            ImVec2(sMin.x + Sx(4.0f), sMax.y - Sx(3.5f)),
            ImVec2(sMin.x + 1.0f + progW, sMax.y - 1.0f),
            colEdge, Sx(2.0f)
        );
        dl->PopClipRect();
    }

    // Search text / placeholder
    bool hasQuery = (app.urlBuf[0] != '\0');
    std::string displayQuery = hasQuery ? TruncateUtf8(app.urlBuf, 44) : std::string(str.searchPlaceholder);
    float querySize = Sx(16.0f);
    ImVec2 qSz = fBold->CalcTextSizeA(querySize, FLT_MAX, 0.0f, displayQuery.c_str());
    float qx = sMin.x + Sx(16.0f);
    float qy = sMin.y + (barH - qSz.y) * 0.5f;
    ImU32 qCol = hasQuery ? mainTxtCol : mutedTxtCol;
    dl->PushClipRect(ImVec2(sMin.x + Sx(10.0f), sMin.y), ImVec2(sMax.x - Sx(12.0f), sMax.y), true);
    dl->AddText(fBold, querySize, ImVec2(qx, qy), qCol, displayQuery.c_str());
    if (!tab->startPageLoading && !app.typeToPage && !app.editingProfileName && ((SDL_GetTicks() / 520) % 2 == 0)) {
        float caretX = hasQuery ? (qx + qSz.x + Sx(2.0f)) : qx;
        if (hasQuery) {
            dl->AddRectFilled(ImVec2(caretX, qy + Sx(1.0f)), ImVec2(caretX + Sx(2.0f), qy + qSz.y - Sx(1.0f)),
                              ImGui::ColorConvertFloat4ToU32(acc.color));
        }
    }
    dl->PopClipRect();

    // Accent IR / GO button on right
    ImVec2 gMin(sMax.x + goGap, barY);
    ImVec2 gMax(gMin.x + goW, barY + barH);
    app.startGoRect = {gMin.x, gMin.y, gMax.x, gMax.y};

    dl->AddRectFilled(ImVec2(gMin.x, gMin.y + Sx(3.0f)), ImVec2(gMax.x, gMax.y + Sx(4.0f)),
                      dark ? IM_COL32(0, 0, 0, 68) : IM_COL32(0, 0, 0, 28), barR);
    DrawLiquidGlassRect(dl, gMin, gMax, barR, acc.color, dark, true, app.glassButtons);
    ImVec2 goSz = fBold->CalcTextSizeA(Sx(16.0f), FLT_MAX, 0.0f, str.goBtn);
    dl->AddText(fBold, Sx(16.0f),
                ImVec2(gMin.x + (goW - goSz.x) * 0.5f, gMin.y + (barH - goSz.y) * 0.5f),
                ImGui::ColorConvertFloat4ToU32(acc.textOnAccent), str.goBtn);

    // 4. Subtle Divider Line
    const float divY = Sx(136.0f);
    ImU32 divCol = dark ? IM_COL32(255, 255, 255, 34) : IM_COL32(0, 0, 0, 28);
    dl->AddLine(ImVec2(marginX, divY), ImVec2(W - marginX, divY), divCol, 1.0f);

    // 5. Console-Style 3x3 Bookmark Cards Grid (up to 9 generous cards, D-Pad/Stick navigable!)
    app.startCardRects.clear();
    if (maxCards == 0) {
        ImVec2 emptySz = fReg->CalcTextSizeA(Sx(15.0f), FLT_MAX, 0.0f, str.noBookmarks);
        dl->AddText(fReg, Sx(15.0f),
                    ImVec2((W - emptySz.x) * 0.5f, Sx(240.0f)),
                    mutedTxtCol, str.noBookmarks);
    } else {
        const float gapX = Sx(14.0f);
        const float gapY = Sx(14.0f);
        const float cardW = (contentW - gapX * (cols - 1)) / static_cast<float>(cols);
        const float cardH = Sx(80.0f);
        const float cardR = Sx(14.0f);
        const float gridTop = Sx(152.0f);

        for (size_t i = 0; i < maxCards; ++i) {
            const auto& bm = app.bookmarks[i];
            app.requestFavicon(bm.url);

            int row = static_cast<int>(i) / cols;
            int col = static_cast<int>(i) % cols;
            bool focused = (static_cast<int>(i) == app.startFocusIdx);
            float focusElapsed = std::clamp(static_cast<float>(SDL_GetTicks() - app.startFocusChangeMs) / 180.0f, 0.0f, 1.0f);
            float focusEase = 1.0f - (1.0f - focusElapsed) * (1.0f - focusElapsed);
            float pop = focused ? Sx(3.0f) * focusEase : 0.0f;

            ImVec2 baseMin(marginX + col * (cardW + gapX), gridTop + row * (cardH + gapY));
            ImVec2 baseMax(baseMin.x + cardW, baseMin.y + cardH);
            app.startCardRects.push_back({{baseMin.x, baseMin.y, baseMax.x, baseMax.y}, bm.url});

            ImVec2 cMin(baseMin.x - pop, baseMin.y - pop);
            ImVec2 cMax(baseMax.x + pop, baseMax.y + pop);

            ImVec4 base = GetBookmarkCardColor(app, bm.url);
            if (focused) {
                base = MixColor(base, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.10f);
            }

            // Elevation shadow (deeper when focused)
            dl->AddRectFilled(
                ImVec2(cMin.x, cMin.y + (focused ? Sx(5.0f) : Sx(3.0f))),
                ImVec2(cMax.x, cMax.y + (focused ? Sx(7.0f) : Sx(4.0f))),
                dark ? IM_COL32(0, 0, 0, focused ? 128 : 74) : IM_COL32(0, 0, 0, focused ? 64 : 32),
                cardR
            );

            DrawLiquidGlassRect(dl, cMin, cMax, cardR, base, dark, true, app.glassButtons);

            // Subtle dark scrim on lower half so text is always crisp
            dl->AddRectFilledMultiColor(
                ImVec2(cMin.x + 1.0f, cMin.y + (cMax.y - cMin.y) * 0.45f),
                ImVec2(cMax.x - 1.0f, cMax.y - 1.0f),
                IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0),
                IM_COL32(0, 0, 0, 48), IM_COL32(0, 0, 0, 48)
            );

            // Crisp console focus ring on selected card
            if (focused) {
                ImU32 ringOuter = dark ? IM_COL32(255, 255, 255, 240) : ImGui::ColorConvertFloat4ToU32(acc.color);
                dl->AddRect(ImVec2(cMin.x - Sx(2.0f), cMin.y - Sx(2.0f)),
                            ImVec2(cMax.x + Sx(2.0f), cMax.y + Sx(2.0f)),
                            ringOuter, cardR + Sx(2.0f), 0, Sx(2.8f));
            }

            // Left frosted favicon medallion
            float badgeSz = Sx(38.0f);
            float iconSz  = Sx(26.0f);
            ImVec2 badgeMin(cMin.x + Sx(12.0f), cMin.y + ((cMax.y - cMin.y) - badgeSz) * 0.5f);
            ImVec2 badgeMax(badgeMin.x + badgeSz, badgeMin.y + badgeSz);
            dl->AddRectFilled(badgeMin, badgeMax, IM_COL32(255, 255, 255, 56), Sx(10.0f));
            DrawFaviconAt(app, dl, bm.url,
                          ImVec2(badgeMin.x + (badgeSz - iconSz) * 0.5f, badgeMin.y + (badgeSz - iconSz) * 0.5f),
                          iconSz);

            // Micro preset badge in top-right (PC / MOB / R) when configured
            std::string micro;
            if (bm.uaMode == BookmarkUaMode::Desktop) micro = "PC";
            else if (bm.uaMode == BookmarkUaMode::Mobile) micro = "MOB";
            if (bm.autoReader) micro = micro.empty() ? "R" : (micro + "·R");
            if (!micro.empty()) {
                float mFont = Sx(9.5f);
                ImVec2 mSz = fBold->CalcTextSizeA(mFont, FLT_MAX, 0.0f, micro.c_str());
                float padX = Sx(5.0f), padY = Sx(2.0f);
                ImVec2 mMax(cMax.x - Sx(8.0f), cMin.y + Sx(7.0f) + mSz.y + padY * 2.0f);
                ImVec2 mMin(mMax.x - mSz.x - padX * 2.0f, cMin.y + Sx(7.0f));
                dl->AddRectFilled(mMin, mMax, IM_COL32(0, 0, 0, 110), Sx(5.0f));
                dl->AddText(fBold, mFont, ImVec2(mMin.x + padX, mMin.y + padY), IM_COL32(255, 255, 255, 240), micro.c_str());
            }

            // Right-side Title + Domain (generous room, clean clipping)
            float textLeft = badgeMax.x + Sx(10.0f);
            float textRight = cMax.x - Sx(10.0f);
            float lum = 0.299f * base.x + 0.587f * base.y + 0.114f * base.z;
            ImU32 cardTxt = (lum > 0.72f) ? IM_COL32(18, 20, 26, 255) : IM_COL32(255, 255, 255, 255);
            ImU32 cardSub = (lum > 0.72f) ? IM_COL32(45, 48, 58, 210) : IM_COL32(238, 242, 252, 210);

            std::string title = TruncateUtf8(bm.title.empty() ? ExtractDomain(bm.url) : bm.title, 15);
            std::string dom = TruncateUtf8(ExtractDomain(bm.url), 18);
            float titleY = cMin.y + Sx(22.0f);
            float domY = cMin.y + Sx(44.0f);

            dl->PushClipRect(ImVec2(textLeft, cMin.y + Sx(6.0f)), ImVec2(std::max(textLeft + Sx(12.0f), textRight), cMax.y - Sx(6.0f)), true);
            if (lum <= 0.72f) {
                dl->AddText(fBold, Sx(15.5f), ImVec2(textLeft, titleY + 1.0f), IM_COL32(0, 0, 0, 95), title.c_str());
            }
            dl->AddText(fBold, Sx(15.5f), ImVec2(textLeft, titleY), cardTxt, title.c_str());
            dl->AddText(fReg, Sx(12.0f), ImVec2(textLeft, domY), cardSub, dom.c_str());
            dl->PopClipRect();
        }
    }

    // 6. Subtle bottom navigation hint strip
    const char* hintTxt = Tr(app.lang,
        "D-Pad / Analógico: Navegar   •   A: Abrir   •   L / R: Abas",
        "D-Pad / Stick: Navigate   •   A: Open   •   L / R: Tabs",
        "D-Pad / Stick: Navegar   •   A: Abrir   •   L / R: Pestañas",
        "Крестовина / Стик: Выбор   •   A: Открыть   •   L / R: Вкладки",
        "Croix / Stick : Naviguer   •   A : Ouvrir   •   L / R : Onglets",
        "Steuerkreuz / Stick: Wählen   •   A: Öffnen   •   L / R: Tabs");
    float hFont = Sx(12.0f);
    ImVec2 hSz = fReg->CalcTextSizeA(hFont, FLT_MAX, 0.0f, hintTxt);
    dl->AddText(fReg, hFont, ImVec2((W - hSz.x) * 0.5f, H - Sx(26.0f)), mutedTxtCol, hintTxt);
}

// -------------------- DRAWING --------------------
static void EnsureAppIconTexture(AppState& app) {
    if (app.appIconReadyToUpload && app.appIconRgba.size() == AppState::kAppIconSize * AppState::kAppIconSize * 4) {
        if (!app.appIconTex) glGenTextures(1, &app.appIconTex);
        glBindTexture(GL_TEXTURE_2D, app.appIconTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, AppState::kAppIconSize, AppState::kAppIconSize, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, app.appIconRgba.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        app.appIconReadyToUpload = false;
        app.appIconRgba.clear();
        app.appIconRgba.shrink_to_fit();
    }
}

static void DrawLangFlagIcon(ImDrawList* dl, ImVec2 pos, ImVec2 sz, Lang lang) {
    float x = pos.x, y = pos.y, w = sz.x, h = sz.y;
    float r = std::min(w, h) * 0.16f;
    dl->PushClipRect(pos, ImVec2(x + w, y + h), true);
    if (lang == Lang::PtBr) {
        dl->AddRectFilled(pos, ImVec2(x + w, y + h), IM_COL32(0, 156, 59, 255), r);
        ImVec2 pts[4] = {
            ImVec2(x + w * 0.5f, y + h * 0.14f),
            ImVec2(x + w * 0.86f, y + h * 0.5f),
            ImVec2(x + w * 0.5f, y + h * 0.86f),
            ImVec2(x + w * 0.14f, y + h * 0.5f)
        };
        dl->AddConvexPolyFilled(pts, 4, IM_COL32(255, 223, 0, 255));
        dl->AddCircleFilled(ImVec2(x + w * 0.5f, y + h * 0.5f), h * 0.21f, IM_COL32(0, 39, 118, 255), 16);
    } else if (lang == Lang::En) {
        dl->AddRectFilled(pos, ImVec2(x + w, y + h), IM_COL32(255, 255, 255, 255), r);
        for (int i = 0; i < 7; i += 2) {
            dl->AddRectFilled(ImVec2(x, y + h * (i / 7.0f)), ImVec2(x + w, y + h * ((i + 1) / 7.0f)), IM_COL32(191, 10, 48, 255));
        }
        dl->AddRectFilled(pos, ImVec2(x + w * 0.45f, y + h * 0.54f), IM_COL32(0, 40, 104, 255));
        dl->AddCircleFilled(ImVec2(x + w * 0.15f, y + h * 0.18f), h * 0.05f, IM_COL32(255, 255, 255, 255), 8);
        dl->AddCircleFilled(ImVec2(x + w * 0.30f, y + h * 0.18f), h * 0.05f, IM_COL32(255, 255, 255, 255), 8);
        dl->AddCircleFilled(ImVec2(x + w * 0.22f, y + h * 0.36f), h * 0.05f, IM_COL32(255, 255, 255, 255), 8);
    } else if (lang == Lang::Es) {
        dl->AddRectFilled(pos, ImVec2(x + w, y + h * 0.26f), IM_COL32(170, 21, 27, 255));
        dl->AddRectFilled(ImVec2(x, y + h * 0.26f), ImVec2(x + w, y + h * 0.74f), IM_COL32(241, 191, 0, 255));
        dl->AddRectFilled(ImVec2(x, y + h * 0.74f), ImVec2(x + w, y + h), IM_COL32(170, 21, 27, 255));
        dl->AddRectFilled(ImVec2(x + w * 0.24f, y + h * 0.37f), ImVec2(x + w * 0.36f, y + h * 0.63f), IM_COL32(170, 21, 27, 255), 2.0f);
    } else if (lang == Lang::Ru) {
        dl->AddRectFilled(pos, ImVec2(x + w, y + h * 0.34f), IM_COL32(255, 255, 255, 255));
        dl->AddRectFilled(ImVec2(x, y + h * 0.34f), ImVec2(x + w, y + h * 0.67f), IM_COL32(0, 57, 166, 255));
        dl->AddRectFilled(ImVec2(x, y + h * 0.67f), ImVec2(x + w, y + h), IM_COL32(213, 43, 30, 255));
    } else if (lang == Lang::Fr) {
        dl->AddRectFilled(pos, ImVec2(x + w * 0.34f, y + h), IM_COL32(0, 85, 164, 255));
        dl->AddRectFilled(ImVec2(x + w * 0.34f, y), ImVec2(x + w * 0.67f, y + h), IM_COL32(255, 255, 255, 255));
        dl->AddRectFilled(ImVec2(x + w * 0.67f, y), ImVec2(x + w, y + h), IM_COL32(239, 65, 53, 255));
    } else {
        dl->AddRectFilled(pos, ImVec2(x + w, y + h * 0.34f), IM_COL32(20, 20, 24, 255));
        dl->AddRectFilled(ImVec2(x, y + h * 0.34f), ImVec2(x + w, y + h * 0.67f), IM_COL32(221, 0, 0, 255));
        dl->AddRectFilled(ImVec2(x, y + h * 0.67f), ImVec2(x + w, y + h), IM_COL32(255, 206, 0, 255));
    }
    dl->PopClipRect();
    dl->AddRect(pos, ImVec2(x + w, y + h), IM_COL32(255, 255, 255, 90), r, 0, 1.0f);
}

static void DrawDeviceIcon(ImDrawList* dl, ImVec2 center, float sz, bool isMobile, ImU32 col) {
    if (isMobile) {
        float w = sz * 0.58f, h = sz * 0.92f;
        ImVec2 p0(center.x - w * 0.5f, center.y - h * 0.5f);
        ImVec2 p1(center.x + w * 0.5f, center.y + h * 0.5f);
        dl->AddRect(p0, p1, col, sz * 0.14f, 0, 2.0f);
        dl->AddRectFilled(ImVec2(p0.x + w * 0.16f, p0.y + h * 0.14f), ImVec2(p1.x - w * 0.16f, p1.y - h * 0.20f),
                          (col & 0x00FFFFFFu) | 0x44000000u, 2.0f);
        dl->AddCircleFilled(ImVec2(center.x, p1.y - h * 0.10f), sz * 0.055f, col, 8);
    } else {
        float w = sz * 0.88f, h = sz * 0.56f;
        ImVec2 s0(center.x - w * 0.5f, center.y - h * 0.55f);
        ImVec2 s1(center.x + w * 0.5f, center.y + h * 0.30f);
        dl->AddRect(s0, s1, col, sz * 0.08f, 0, 2.0f);
        dl->AddRectFilled(ImVec2(s0.x + 2.5f, s0.y + 2.5f), ImVec2(s1.x - 2.5f, s1.y - 2.5f),
                          (col & 0x00FFFFFFu) | 0x44000000u, 1.0f);
        dl->AddRectFilled(ImVec2(center.x - sz * 0.56f, s1.y + 2.0f),
                          ImVec2(center.x + sz * 0.56f, s1.y + sz * 0.14f), col, 2.0f);
    }
}

static void DrawSearchLogoIcon(ImDrawList* dl, ImVec2 center, float r, SearchEngine eng) {
    if (eng == SearchEngine::Google) {
        dl->AddCircleFilled(center, r, IM_COL32(255, 255, 255, 245), 20);
        dl->PathArcTo(center, r * 0.62f, -0.5f, 1.2f, 12);
        dl->PathStroke(IM_COL32(66, 133, 244, 255), 0, r * 0.34f);
        dl->PathArcTo(center, r * 0.62f, 1.2f, 2.6f, 12);
        dl->PathStroke(IM_COL32(52, 168, 83, 255), 0, r * 0.34f);
        dl->PathArcTo(center, r * 0.62f, 2.6f, 4.0f, 12);
        dl->PathStroke(IM_COL32(251, 188, 5, 255), 0, r * 0.34f);
        dl->PathArcTo(center, r * 0.62f, 4.0f, 5.4f, 12);
        dl->PathStroke(IM_COL32(234, 67, 53, 255), 0, r * 0.34f);
        dl->AddRectFilled(ImVec2(center.x, center.y - r * 0.14f),
                          ImVec2(center.x + r * 0.72f, center.y + r * 0.14f), IM_COL32(66, 133, 244, 255));
    } else if (eng == SearchEngine::Brave) {
        dl->AddCircleFilled(center, r, IM_COL32(251, 84, 43, 255), 20);
        ImVec2 pts[6] = {
            ImVec2(center.x - r * 0.45f, center.y - r * 0.42f),
            ImVec2(center.x + r * 0.45f, center.y - r * 0.42f),
            ImVec2(center.x + r * 0.52f, center.y + r * 0.05f),
            ImVec2(center.x, center.y + r * 0.56f),
            ImVec2(center.x - r * 0.52f, center.y + r * 0.05f),
            ImVec2(center.x - r * 0.45f, center.y - r * 0.42f)
        };
        dl->AddConvexPolyFilled(pts, 5, IM_COL32(255, 255, 255, 240));
        dl->AddTriangleFilled(ImVec2(center.x - r * 0.22f, center.y - r * 0.12f),
                              ImVec2(center.x + r * 0.22f, center.y - r * 0.12f),
                              ImVec2(center.x, center.y + r * 0.22f), IM_COL32(251, 84, 43, 255));
    } else {
        // DuckDuckGo / DuckDuckGo Lite
        dl->AddCircleFilled(center, r, eng == SearchEngine::DdgLite ? IM_COL32(42, 136, 224, 255) : IM_COL32(222, 88, 51, 255), 20);
        dl->AddCircleFilled(ImVec2(center.x - r * 0.08f, center.y - r * 0.05f), r * 0.44f, IM_COL32(255, 255, 255, 245), 16);
        dl->AddTriangleFilled(ImVec2(center.x + r * 0.18f, center.y - r * 0.08f),
                              ImVec2(center.x + r * 0.72f, center.y + r * 0.04f),
                              ImVec2(center.x + r * 0.16f, center.y + r * 0.22f), IM_COL32(255, 200, 35, 255));
        dl->AddCircleFilled(ImVec2(center.x - r * 0.06f, center.y - r * 0.16f), r * 0.09f, IM_COL32(30, 35, 45, 255), 8);
    }
}

static void DrawWelcomeTop(AppState& app) {
    EnsureAppIconTexture(app);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const auto& acc = kAccents[app.accentIdx];
    const bool dark = app.isDarkUi();
    const Lang L = app.lang;
    const float W = static_cast<float>(g_panelW);
    const float H = static_cast<float>(g_panelH);

    // Smooth step transition easing (0..1 in 280ms)
    uint32_t elapsed = SDL_GetTicks() - app.welcomeStepStartMs;
    float t = std::clamp(static_cast<float>(elapsed) / 280.0f, 0.0f, 1.0f);
    float ease = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
    float slideY = (1.0f - ease) * Sx(14.0f);
    float pulse = 0.5f + 0.5f * std::sin(SDL_GetTicks() * 0.003f);

    // Clean theme-aware backdrop with subtle accent glow
    ImVec4 bgBase = dark ? ImVec4(0.075f, 0.080f, 0.098f, 1.0f) : ImVec4(0.965f, 0.968f, 0.980f, 1.0f);
    ImVec4 bgTL = MixColor(bgBase, acc.color, dark ? 0.14f : 0.07f);
    ImVec4 bgBR = MixColor(bgBase, acc.color, dark ? 0.08f : 0.04f);
    dl->AddRectFilledMultiColor(
        ImVec2(0, 0), ImVec2(W, H),
        ImGui::ColorConvertFloat4ToU32(bgTL),
        ImGui::ColorConvertFloat4ToU32(bgBase),
        ImGui::ColorConvertFloat4ToU32(bgBR),
        ImGui::ColorConvertFloat4ToU32(bgBase)
    );

    ImFont* fBold = app.fontBold ? app.fontBold : ImGui::GetFont();
    ImFont* fReg  = app.fontRegular ? app.fontRegular : ImGui::GetFont();
    ImU32 inkCol = dark ? IM_COL32(246, 248, 255, 255) : IM_COL32(24, 26, 34, 255);
    ImU32 mutCol = dark ? IM_COL32(170, 176, 198, 255) : IM_COL32(88, 92, 110, 255);
    ImU32 accU32 = ImGui::ColorConvertFloat4ToU32(acc.color);

    if (app.welcomeStep == 0) {
        // Screen 0: Boot Splash — centered pixel-art BananaBrowser icon with gentle pulse
        float iconSz = Sx(168.0f) + pulse * Sx(5.0f);
        float cx = W * 0.5f, cy = H * 0.5f;
        dl->AddCircleFilled(ImVec2(cx, cy), iconSz * 0.62f,
                            ImGui::ColorConvertFloat4ToU32(ImVec4(acc.color.x, acc.color.y, acc.color.z, 0.10f + 0.06f * pulse)), 36);
        if (app.appIconTex) {
            dl->AddImage(static_cast<ImTextureID>(app.appIconTex),
                         ImVec2(cx - iconSz * 0.5f, cy - iconSz * 0.5f),
                         ImVec2(cx + iconSz * 0.5f, cy + iconSz * 0.5f));
        }
        return;
    }

    // Steps 1..5: Two-line hero headline ("Line 1" normal + "Line 2" big accent) + "Passo X / 5" at bottom
    const char* line1[5] = {
        Tr(L, "Bem-vindo ao", "Welcome to", "Bienvenido a", "Добро пожаловать в", "Bienvenue dans", "Willkommen bei"),
        Tr(L, "Qual o seu", "What's your", "¿Cuál es tu", "Какой у вас", "Quel est votre", "Wie ist dein"),
        Tr(L, "Personalize a", "Customize", "Personaliza la", "Настройте", "Personnalisez", "Gestalte das"),
        Tr(L, "Experiência de", "Browsing", "Experiencia de", "Режим", "Expérience de", "Surfen &"),
        Tr(L, "Conheça os", "Learn the", "Conoce los", "Изучите", "Découvrez les", "Entdecke die")
    };
    const char* line2[5] = {
        "BananaBrowser",
        Tr(L, "Nickname?", "Nickname?", "Apodo?", "никнейм?", "pseudo ?", "Spitzname?"),
        Tr(L, "Aparência", "Appearance", "Apariencia", "оформление", "l'apparence", "Aussehen"),
        Tr(L, "Navegação", "Experience", "Navegación", "навигации", "navigation", "Navigation"),
        Tr(L, "Atalhos", "Shortcuts", "Atajos", "кнопки", "raccourcis", "Kürzel")
    };

    int idx = std::clamp(app.welcomeStep - 1, 0, 4);
    float cy = H * 0.44f + slideY;
    ImVec2 s1 = fReg->CalcTextSizeA(Sx(22.0f), FLT_MAX, 0.0f, line1[idx]);
    ImVec2 s2 = fBold->CalcTextSizeA(Sx(36.0f), FLT_MAX, 0.0f, line2[idx]);
    dl->AddText(fReg, Sx(22.0f), ImVec2((W - s1.x) * 0.5f, cy - Sx(34.0f)), inkCol, line1[idx]);
    dl->AddText(fBold, Sx(36.0f), ImVec2((W - s2.x) * 0.5f, cy - Sx(4.0f)), accU32, line2[idx]);

    // Live sub-preview on top screen for Step 2 (Nickname) & Step 3 (Appearance)
    if (app.welcomeStep == 2) {
        std::string greet = GetTimeGreeting(L);
        std::string prev = app.userName.empty() ? (greet + "!") : (greet + ", " + app.userName + "!");
        ImVec2 ps = fBold->CalcTextSizeA(Sx(18.0f), FLT_MAX, 0.0f, prev.c_str());
        dl->AddText(fBold, Sx(18.0f), ImVec2((W - ps.x) * 0.5f, cy + Sx(52.0f)), mutCol, prev.c_str());
    } else if (app.welcomeStep == 3) {
        const char* thLbl = app.isDarkUi() ? Tr(L, "Escuro", "Dark", "Oscuro", "Тёмная", "Sombre", "Dunkel")
                                           : Tr(L, "Claro", "Light", "Claro", "Светлая", "Clair", "Hell");
        const char* acLbl = (L == Lang::PtBr) ? kAccents[app.accentIdx].namePt : kAccents[app.accentIdx].nameEn;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s  •  %s", thLbl, acLbl);
        ImVec2 ps = fBold->CalcTextSizeA(Sx(17.0f), FLT_MAX, 0.0f, buf);
        dl->AddText(fBold, Sx(17.0f), ImVec2((W - ps.x) * 0.5f, cy + Sx(52.0f)), mutCol, buf);
    }

    char stepLbl[32];
    std::snprintf(stepLbl, sizeof(stepLbl), "%s %d / 5", Tr(L, "Passo", "Step", "Paso", "Шаг", "Étape", "Schritt"), app.welcomeStep);
    ImVec2 stSz = fReg->CalcTextSizeA(Sx(15.0f), FLT_MAX, 0.0f, stepLbl);
    dl->AddText(fReg, Sx(15.0f), ImVec2((W - stSz.x) * 0.5f, H - Sx(42.0f)), mutCol, stepLbl);
}

static void DrawWhatsNewTop(AppState& app) {
    EnsureAppIconTexture(app);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const auto& acc = kAccents[app.accentIdx];
    const bool dark = app.isDarkUi();
    const Lang L = app.lang;
    const float W = static_cast<float>(g_panelW);
    const float H = static_cast<float>(g_panelH);

    ImVec4 bgBase = dark ? ImVec4(0.075f, 0.080f, 0.098f, 1.0f) : ImVec4(0.965f, 0.968f, 0.980f, 1.0f);
    ImVec4 bgTL = MixColor(bgBase, acc.color, dark ? 0.16f : 0.08f);
    ImVec4 bgBR = MixColor(bgBase, acc.color, dark ? 0.08f : 0.04f);
    dl->AddRectFilledMultiColor(
        ImVec2(0, 0), ImVec2(W, H),
        ImGui::ColorConvertFloat4ToU32(bgTL),
        ImGui::ColorConvertFloat4ToU32(bgBase),
        ImGui::ColorConvertFloat4ToU32(bgBR),
        ImGui::ColorConvertFloat4ToU32(bgBase)
    );

    ImFont* fBold = app.fontBold ? app.fontBold : ImGui::GetFont();
    ImFont* fReg  = app.fontRegular ? app.fontRegular : ImGui::GetFont();
    ImU32 inkCol = dark ? IM_COL32(246, 248, 255, 255) : IM_COL32(24, 26, 34, 255);
    ImU32 mutCol = dark ? IM_COL32(170, 176, 198, 255) : IM_COL32(88, 92, 110, 255);
    ImU32 accU32 = ImGui::ColorConvertFloat4ToU32(acc.color);

    const float iconSz = Sx(112.0f);
    const float cx = W * 0.5f;
    const float iconCy = H * 0.31f;
    dl->AddCircleFilled(ImVec2(cx, iconCy), iconSz * 0.62f,
                        ImGui::ColorConvertFloat4ToU32(ImVec4(acc.color.x, acc.color.y, acc.color.z, 0.14f)), 32);
    if (app.appIconTex) {
        dl->AddImage(static_cast<ImTextureID>(app.appIconTex),
                     ImVec2(cx - iconSz * 0.5f, iconCy - iconSz * 0.5f),
                     ImVec2(cx + iconSz * 0.5f, iconCy + iconSz * 0.5f));
    }

    const char* title = Tr(L, "Novidades da Atualização", "What's New", "Novedades",
                           "Что нового", "Nouveautés", "Neuigkeiten");
    ImVec2 ts = fBold->CalcTextSizeA(Sx(30.0f), FLT_MAX, 0.0f, title);
    dl->AddText(fBold, Sx(30.0f), ImVec2((W - ts.x) * 0.5f, H * 0.54f), inkCol, title);

    char verBadge[32];
    std::snprintf(verBadge, sizeof(verBadge), "BananaBrowser v%s", kAppVersion);
    ImVec2 vs = fBold->CalcTextSizeA(Sx(18.0f), FLT_MAX, 0.0f, verBadge);
    float pillW = vs.x + Sx(28.0f);
    float pillH = Sx(34.0f);
    ImVec2 pMin((W - pillW) * 0.5f, H * 0.65f);
    ImVec2 pMax(pMin.x + pillW, pMin.y + pillH);
    dl->AddRectFilled(pMin, pMax, accU32, Sx(17.0f));
    dl->AddText(fBold, Sx(18.0f),
                ImVec2(pMin.x + (pillW - vs.x) * 0.5f, pMin.y + (pillH - vs.y) * 0.5f),
                ImGui::ColorConvertFloat4ToU32(acc.textOnAccent), verBadge);

    const char* sub = Tr(L, "Veja abaixo as melhorias e correções desta versão",
                         "Check below what changed in this release",
                         "Mira abajo las mejoras y correcciones de esta versión",
                         "Ниже список улучшений и исправлений этой версии",
                         "Découvrez ci-dessous les nouveautés de cette version",
                         "Unten findest du alle Neuerungen dieser Version");
    ImVec2 ss = fReg->CalcTextSizeA(Sx(15.0f), FLT_MAX, 0.0f, sub);
    dl->AddText(fReg, Sx(15.0f), ImVec2((W - ss.x) * 0.5f, H * 0.79f), mutCol, sub);
}

static void DrawSettingsCategoryIcon(ImDrawList* dl, ImVec2 c, float sz, int kind, ImU32 col) {
    float r = sz * 0.44f;
    float th = std::max(1.8f, sz * 0.075f);
    if (kind == 0) {
        // Browsing: Globe
        dl->AddCircle(c, r, col, 24, th);
        dl->AddEllipse(c, ImVec2(r * 0.48f, r), col, 0.0f, 20, th * 0.85f);
        dl->AddLine(ImVec2(c.x - r, c.y), ImVec2(c.x + r, c.y), col, th * 0.85f);
    } else if (kind == 1) {
        // Appearance: Sun / Palette
        dl->AddCircle(c, r * 0.52f, col, 18, th);
        for (int i = 0; i < 8; ++i) {
            float a = i * 0.785398f;
            dl->AddLine(ImVec2(c.x + std::cos(a) * r * 0.72f, c.y + std::sin(a) * r * 0.72f),
                        ImVec2(c.x + std::cos(a) * r, c.y + std::sin(a) * r), col, th);
        }
    } else if (kind == 2) {
        // General: Sliders / Gear
        for (int i = -1; i <= 1; ++i) {
            float y = c.y + i * r * 0.56f;
            dl->AddLine(ImVec2(c.x - r, y), ImVec2(c.x + r, y), col, th);
            float kx = c.x + (i == 0 ? -r * 0.35f : r * 0.35f);
            dl->AddCircleFilled(ImVec2(kx, y), r * 0.22f, col, 12);
        }
    } else if (kind == 3) {
        // Privacy: Shield
        ImVec2 pts[5] = {
            ImVec2(c.x, c.y - r),
            ImVec2(c.x + r * 0.85f, c.y - r * 0.55f),
            ImVec2(c.x + r * 0.65f, c.y + r * 0.35f),
            ImVec2(c.x, c.y + r),
            ImVec2(c.x - r * 0.65f, c.y + r * 0.35f)
        };
        ImVec2 pts6[6] = {pts[0], pts[1], pts[2], pts[3], pts[4], ImVec2(c.x - r * 0.85f, c.y - r * 0.55f)};
        dl->AddPolyline(pts6, 6, col, ImDrawFlags_Closed, th);
        dl->AddLine(ImVec2(c.x - r * 0.3f, c.y + r * 0.05f), ImVec2(c.x - r * 0.05f, c.y + r * 0.3f), col, th);
        dl->AddLine(ImVec2(c.x - r * 0.05f, c.y + r * 0.3f), ImVec2(c.x + r * 0.38f, c.y - r * 0.25f), col, th);
    } else if (kind == 4) {
        // Controls: Gamepad
        dl->AddRect(ImVec2(c.x - r, c.y - r * 0.58f), ImVec2(c.x + r, c.y + r * 0.58f), col, r * 0.42f, 0, th);
        dl->AddLine(ImVec2(c.x - r * 0.55f, c.y), ImVec2(c.x - r * 0.20f, c.y), col, th);
        dl->AddLine(ImVec2(c.x - r * 0.375f, c.y - r * 0.175f), ImVec2(c.x - r * 0.375f, c.y + r * 0.175f), col, th);
        dl->AddCircleFilled(ImVec2(c.x + r * 0.32f, c.y - r * 0.14f), r * 0.12f, col, 8);
        dl->AddCircleFilled(ImVec2(c.x + r * 0.54f, c.y + r * 0.14f), r * 0.12f, col, 8);
    } else if (kind == 5) {
        // Debug: Chip / Terminal
        dl->AddRect(ImVec2(c.x - r * 0.65f, c.y - r * 0.65f), ImVec2(c.x + r * 0.65f, c.y + r * 0.65f), col, r * 0.16f, 0, th);
        dl->AddLine(ImVec2(c.x - r * 0.35f, c.y - r * 0.15f), ImVec2(c.x - r * 0.05f, c.y + r * 0.05f), col, th);
        dl->AddLine(ImVec2(c.x - r * 0.05f, c.y + r * 0.05f), ImVec2(c.x - r * 0.35f, c.y + r * 0.25f), col, th);
        dl->AddLine(ImVec2(c.x + r * 0.05f, c.y + r * 0.25f), ImVec2(c.x + r * 0.38f, c.y + r * 0.25f), col, th);
    } else if (kind == 6) {
        // About: Info circle
        dl->AddCircle(c, r * 0.90f, col, 24, th);
        dl->AddCircleFilled(ImVec2(c.x, c.y - r * 0.38f), r * 0.12f, col, 10);
        dl->AddLine(ImVec2(c.x, c.y - r * 0.10f), ImVec2(c.x, c.y + r * 0.48f), col, th * 1.15f);
    } else {
        // Exit: Power symbol
        dl->PathArcTo(c, r * 0.80f, -0.95f, 4.10f, 20);
        dl->PathStroke(col, 0, th);
        dl->AddLine(ImVec2(c.x, c.y - r * 0.95f), ImVec2(c.x, c.y - r * 0.10f), col, th);
    }
}

static ImU32 GetSettingsCategoryColor(int kind, bool dark) {
    static const ImU32 kColsDark[8] = {
        IM_COL32(88, 166, 255, 255),  // Browsing - Blue
        IM_COL32(250, 188, 42, 255),  // Appearance - Amber
        IM_COL32(150, 198, 255, 255), // General - Sky
        IM_COL32(72, 214, 134, 255),  // Privacy - Green
        IM_COL32(180, 136, 255, 255), // Controls - Violet
        IM_COL32(255, 148, 72, 255),  // Debug - Orange
        IM_COL32(120, 210, 230, 255), // About - Cyan
        IM_COL32(245, 95, 105, 255)   // Exit - Red
    };
    static const ImU32 kColsLight[8] = {
        IM_COL32(38, 118, 224, 255),
        IM_COL32(224, 148, 14, 255),
        IM_COL32(58, 128, 214, 255),
        IM_COL32(36, 168, 92, 255),
        IM_COL32(132, 82, 222, 255),
        IM_COL32(220, 102, 24, 255),
        IM_COL32(24, 148, 178, 255),
        IM_COL32(210, 52, 66, 255)
    };
    int idx = std::clamp(kind, 0, 7);
    return dark ? kColsDark[idx] : kColsLight[idx];
}

static void DrawSettingsTop(AppState& app) {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const BananaPalette pal = GetEffectivePalette(app);
    const bool dark = app.isDarkUi();
    const float W = static_cast<float>(g_panelW);
    const float H = static_cast<float>(g_panelH);

    // Subtle BananaOS screen backdrop + central rounded info card
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), ImGui::ColorConvertFloat4ToU32(pal.screenBg));
    ImVec2 cMin(Sx(26.0f), Sx(20.0f));
    ImVec2 cMax(W - Sx(26.0f), H - Sx(20.0f));
    DrawBananaBox(dl, cMin, cMax, Sx(18.0f), pal.panelBand, pal.panelBody, pal.panelLow, pal.edge, pal.shadow, 2.0f);

    // Subtle dotted accent strips near top & bottom edges (matching BananaOS 0.8)
    ImU32 dotCol = ImGui::ColorConvertFloat4ToU32(ImVec4(pal.muted.x, pal.muted.y, pal.muted.z, 0.35f));
    for (float x = cMin.x + Sx(22.0f); x < cMax.x - Sx(20.0f); x += Sx(10.0f)) {
        dl->AddCircleFilled(ImVec2(x, cMin.y + Sx(10.0f)), Sx(1.3f), dotCol, 4);
        dl->AddCircleFilled(ImVec2(x, cMax.y - Sx(10.0f)), Sx(1.3f), dotCol, 4);
    }

    ImFont* fBold = app.fontBold ? app.fontBold : ImGui::GetFont();
    ImFont* fReg  = app.fontRegular ? app.fontRegular : ImGui::GetFont();

    ImU32 catCol = GetSettingsCategoryColor(app.settingsTopIconKind, dark);
    ImVec2 iconCenter(cMin.x + Sx(66.0f), cMin.y + Sx(66.0f));
    DrawSettingsCategoryIcon(dl, iconCenter, Sx(64.0f), app.settingsTopIconKind, catCol);

    float tx = cMin.x + Sx(122.0f);
    if (!app.settingsTopBread.empty()) {
        dl->AddText(fBold, Sx(14.0f), ImVec2(tx, cMin.y + Sx(30.0f)),
                    ImGui::ColorConvertFloat4ToU32(pal.muted), app.settingsTopBread.c_str());
    }
    if (!app.settingsTopTitle.empty()) {
        dl->AddText(fBold, Sx(26.0f), ImVec2(tx, cMin.y + Sx(52.0f)),
                    ImGui::ColorConvertFloat4ToU32(pal.ink), app.settingsTopTitle.c_str());
    }
    if (!app.settingsTopSub.empty()) {
        dl->AddText(fReg, Sx(17.0f), ImVec2(tx, cMin.y + Sx(86.0f)),
                    ImGui::ColorConvertFloat4ToU32(pal.muted), app.settingsTopSub.c_str());
    }

    if (!app.settingsTopDesc.empty()) {
        dl->AddText(fReg, Sx(18.0f), ImVec2(cMin.x + Sx(34.0f), cMin.y + Sx(140.0f)),
                    ImGui::ColorConvertFloat4ToU32(pal.ink), app.settingsTopDesc.c_str(),
                    nullptr, (cMax.x - cMin.x) - Sx(68.0f));
    }
}

static void DrawTabErrorScreen(AppState& app, WebTab* tab) {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const BananaPalette pal = GetEffectivePalette(app);
    const ActiveAccent acc = GetActiveAccent(app);
    const Lang L = app.lang;
    const float W = static_cast<float>(g_panelW);
    const float H = static_cast<float>(g_panelH);

    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), ImGui::ColorConvertFloat4ToU32(pal.screenBg));
    ImVec2 cMin(Sx(54.0f), Sx(82.0f));
    ImVec2 cMax(W - Sx(54.0f), H - Sx(82.0f));
    DrawBananaBox(dl, cMin, cMax, Sx(18.0f), pal.panelBand, pal.panelBody, pal.panelLow, pal.edge, pal.shadow, 2.0f);

    ImFont* fBold = app.fontBold ? app.fontBold : ImGui::GetFont();
    ImFont* fReg  = app.fontRegular ? app.fontRegular : ImGui::GetFont();
    ImU32 inkCol  = ImGui::ColorConvertFloat4ToU32(pal.ink);
    ImU32 mutCol  = ImGui::ColorConvertFloat4ToU32(pal.muted);
    ImU32 accCol  = ImGui::ColorConvertFloat4ToU32(acc.color);

    const float cx = W * 0.5f;
    const float badgeY = cMin.y + Sx(58.0f);
    dl->AddCircleFilled(ImVec2(cx, badgeY), Sx(28.0f), IM_COL32(232, 86, 74, 42), 28);
    dl->AddCircle(ImVec2(cx, badgeY), Sx(28.0f), IM_COL32(232, 86, 74, 230), 28, Sx(2.4f));
    ImVec2 bangSz = fBold->CalcTextSizeA(Sx(30.0f), FLT_MAX, 0.0f, "!");
    dl->AddText(fBold, Sx(30.0f), ImVec2(cx - bangSz.x * 0.5f, badgeY - bangSz.y * 0.5f), IM_COL32(238, 96, 84, 255), "!");

    const char* title = Tr(L, "Esta aba fechou inesperadamente",
                              "This tab closed unexpectedly",
                              "Esta pestaña se cerró inesperadamente",
                              "Эта вкладка неожиданно закрылась",
                              "Cet onglet s'est fermé de façon inattendue",
                              "Dieser Tab wurde unerwartet beendet");
    ImVec2 ts = fBold->CalcTextSizeA(Sx(20.0f), FLT_MAX, 0.0f, title);
    dl->AddText(fBold, Sx(20.0f), ImVec2((W - ts.x) * 0.5f, cMin.y + Sx(106.0f)), inkCol, title);

    std::string dom = (tab && !tab->url.empty()) ? TruncateUtf8(ExtractDomain(tab->url), 42) : std::string();
    if (!dom.empty()) {
        ImVec2 ds = fReg->CalcTextSizeA(Sx(15.0f), FLT_MAX, 0.0f, dom.c_str());
        dl->AddText(fReg, Sx(15.0f), ImVec2((W - ds.x) * 0.5f, cMin.y + Sx(138.0f)), mutCol, dom.c_str());
    }

    const char* cta = Tr(L, "Toque na tela, aperte A ou ↻ para recarregar",
                            "Tap screen, press A, or tap ↻ to reload",
                            "Toca la pantalla, pulsa A o ↻ para recargar",
                            "Коснитесь экрана, нажмите A или ↻ для перезагрузки",
                            "Touchez l'écran, appuyez sur A ou ↻ pour recharger",
                            "Bildschirm antippen, A oder ↻ zum Neuladen");
    ImVec2 cs = fBold->CalcTextSizeA(Sx(15.5f), FLT_MAX, 0.0f, cta);
    float pillW = std::min(cMax.x - cMin.x - Sx(32.0f), cs.x + Sx(32.0f));
    float pillH = Sx(40.0f);
    ImVec2 pMin((W - pillW) * 0.5f, cMax.y - Sx(66.0f));
    ImVec2 pMax(pMin.x + pillW, pMin.y + pillH);
    dl->AddRectFilled(pMin, pMax, accCol, Sx(20.0f));
    dl->AddText(fBold, Sx(15.5f),
                ImVec2(pMin.x + (pillW - cs.x) * 0.5f, pMin.y + (pillH - cs.y) * 0.5f),
                ImGui::ColorConvertFloat4ToU32(acc.textOnAccent), cta);
}

void DrawTopScreen(AppState& app) {
    WebTab* tab = app.currentTab();
    if (tab->eglImgDirty && tab->texId && g_glEGLImageTargetTexture2DOES) {
        struct wpe_dmabuf_pool_entry* oldRetired = nullptr;
        struct wpe_view_backend_dmabuf_pool_fdo* pool = nullptr;
        uint64_t curGen = 0;
        EGLImageKHR imgToBind = EGL_NO_IMAGE_KHR;
        bool handledDmabuf = false;
        {
            std::lock_guard<std::mutex> lk(g_dmabufMtx);
            if (tab->pendingDmabufEntry) {
                handledDmabuf = true;
                oldRetired = tab->retiredDmabufEntry;
                pool = tab->dmabufPool;
                curGen = tab->generation;
                tab->retiredDmabufEntry = tab->currentDmabufEntry;
                tab->currentDmabufEntry = tab->pendingDmabufEntry;
                tab->pendingDmabufEntry = nullptr;
                tab->eglImgDirty = false;
                auto* ed = static_cast<DmabufEntryData*>(wpe_dmabuf_pool_entry_get_user_data(tab->currentDmabufEntry));
                if (ed) imgToBind = ed->eglImg;
            }
        }
        if (handledDmabuf) {
            if (oldRetired && pool) {
                SafeReleaseDmabufEntry(pool, oldRetired, curGen);
            }
            if (imgToBind != EGL_NO_IMAGE_KHR) {
                glBindTexture(GL_TEXTURE_2D, tab->texId);
                g_glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, imgToBind);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glBindTexture(GL_TEXTURE_2D, 0);
            }
        } else if (tab->pendingEglImg) {
            if (tab->retiredEglImg) {
                wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(tab->exportable, tab->retiredEglImg);
            }
            tab->retiredEglImg = tab->currentEglImg;
            tab->currentEglImg = tab->pendingEglImg;
            tab->pendingEglImg = nullptr;
            tab->eglImgDirty = false;

            glBindTexture(GL_TEXTURE_2D, tab->texId);
            g_glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, wpe_fdo_egl_exported_image_get_egl_image(tab->currentEglImg));
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
    } else if (tab->texDirty && tab->texId) {
        GLenum fmt = g_hasBgraExt ? GL_BGRA_EXT : GL_RGBA;
        glBindTexture(GL_TEXTURE_2D, tab->texId);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, g_webW, g_webH, fmt, GL_UNSIGNED_BYTE, tab->rgbaBuf.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        tab->texDirty = false;
    }

    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    if (app.showWelcome) {
        DrawWelcomeTop(app);
    } else if (app.showWhatsNew) {
        DrawWhatsNewTop(app);
    } else if (!app.cinemaMode && app.mode == DeckMode::Settings) {
        DrawSettingsTop(app);
    } else if (tab->showStartPage) {
        DrawStartPage(app);
    } else if (tab->state == TabLifecycleState::ERROR) {
        DrawTabErrorScreen(app, tab);
    } else if (!tab->hasValidFrame) {
        ImU32 fillCol = app.isDarkUi() ? IM_COL32(18, 20, 26, 255) : IM_COL32(242, 244, 248, 255);
        bg->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(static_cast<float>(g_panelW), static_cast<float>(g_panelH)), fillCol);
    } else {
        bg->AddImage(static_cast<ImTextureID>(tab->texId),
                     ImVec2(0.0f, 0.0f), ImVec2(static_cast<float>(g_panelW), static_cast<float>(g_panelH)));
    }

    // Virtual cursor on top screen (controlled by Left Stick + L3 or bottom Trackpad)
    if (app.cursorVisible || app.trackpadMode) {
        uint32_t curNow = SDL_GetTicks();
        if (app.cursorLastMoveMs > 0 && (curNow - app.cursorLastMoveMs > 4500)) {
            app.cursorVisible = false;
        } else if (app.cursorVisible) {
            const auto& acc = kAccents[app.accentIdx];
            float cx = app.cursorX;
            float cy = app.cursorY;
            float s = Sx(1.0f);
            ImVec2 pts[4] = {
                ImVec2(cx, cy),
                ImVec2(cx, cy + 20.0f * s),
                ImVec2(cx + 5.5f * s, cy + 15.0f * s),
                ImVec2(cx + 14.5f * s, cy + 14.0f * s)
            };
            ImVec2 sh[4] = {
                ImVec2(pts[0].x + 2.0f * s, pts[0].y + 2.5f * s),
                ImVec2(pts[1].x + 2.0f * s, pts[1].y + 2.5f * s),
                ImVec2(pts[2].x + 2.0f * s, pts[2].y + 2.5f * s),
                ImVec2(pts[3].x + 2.0f * s, pts[3].y + 2.5f * s)
            };
            bg->AddConvexPolyFilled(sh, 4, IM_COL32(0, 0, 0, 120));
            bg->AddConvexPolyFilled(pts, 4, IM_COL32(250, 252, 255, 255));
            bg->AddPolyline(pts, 4, IM_COL32(20, 24, 28, 255), ImDrawFlags_Closed, 2.2f * s);
            bg->AddCircleFilled(ImVec2(cx + 4.5f * s, cy + 11.5f * s), 2.4f * s,
                                ImGui::ColorConvertFloat4ToU32(acc.color));
        }
    }

    // BananaOS Volume HUD overlay on top screen whenever hardware volume changes
    if (app.volHudPct >= 0 && SDL_GetTicks() < app.volHudUntil) {
        const ActiveAccent acc = GetActiveAccent(app);
        const BananaPalette pal = GetBaseBananaPalette(app.theme);
        const float pillW = Sx(226.0f);
        const float pillH = Sx(38.0f);
        const float px = (static_cast<float>(g_panelW) - pillW) * 0.5f;
        const float py = (!app.topToastText.empty() && SDL_GetTicks() < app.topToastUntil) ? Sx(56.0f) : Sx(14.0f);

        DrawBananaBox(bg, ImVec2(px, py), ImVec2(px + pillW, py + pillH), Sx(10.0f),
                      pal.panelBand, pal.panelBody, pal.panelLow, pal.edge, pal.shadow, 2.0f);

        ImFont* fB = app.fontBold ? app.fontBold : ImGui::GetFont();
        float fSz = Sx(16.0f);
        const char* volLbl = Tr(app.lang, "Vol", "Vol", "Vol", "Громк", "Vol", "Laut.");
        ImVec2 lSz = fB->CalcTextSizeA(fSz, FLT_MAX, 0.0f, volLbl);
        bg->AddText(fB, fSz, ImVec2(px + Sx(12.0f), py + (pillH - lSz.y) * 0.5f - Sx(0.5f)),
                    ImGui::ColorConvertFloat4ToU32(pal.ink), volLbl);

        char pctTxt[24];
        if (app.volHudMuted || app.volHudPct == 0) {
            std::snprintf(pctTxt, sizeof(pctTxt), "%s", Tr(app.lang, "Mudo", "Mute", "Mudo", "Выкл", "Muet", "Stumm"));
        } else {
            std::snprintf(pctTxt, sizeof(pctTxt), "%d%%", app.volHudPct);
        }
        ImVec2 pSz = fB->CalcTextSizeA(fSz, FLT_MAX, 0.0f, pctTxt);
        bg->AddText(fB, fSz, ImVec2(px + pillW - pSz.x - Sx(12.0f), py + (pillH - pSz.y) * 0.5f - Sx(0.5f)),
                    ImGui::ColorConvertFloat4ToU32(pal.ink), pctTxt);

        float barX0 = px + Sx(12.0f) + lSz.x + Sx(10.0f);
        float barX1 = px + pillW - Sx(56.0f);
        float barH = Sx(11.0f);
        float barY0 = py + (pillH - barH) * 0.5f;
        if (barX1 > barX0 + Sx(20.0f)) {
            bg->AddRectFilled(ImVec2(barX0, barY0), ImVec2(barX1, barY0 + barH),
                              ImGui::ColorConvertFloat4ToU32(pal.panelLow), Sx(5.0f));
            float frac = app.volHudMuted ? 0.0f : (std::clamp(app.volHudPct, 0, 100) / 100.0f);
            if (frac > 0.01f) {
                bg->AddRectFilled(ImVec2(barX0, barY0), ImVec2(barX0 + (barX1 - barX0) * frac, barY0 + barH),
                                  ImGui::ColorConvertFloat4ToU32(acc.color), Sx(5.0f));
            }
            bg->AddRect(ImVec2(barX0, barY0), ImVec2(barX1, barY0 + barH),
                        ImGui::ColorConvertFloat4ToU32(pal.edge), Sx(5.0f), 0, Sx(1.4f));
        }
    }

    // Subtle Zen translucent HUD pill on top screen (e.g., when pressing R2 to switch video aspect ratio)
    if (!app.topToastText.empty() && SDL_GetTicks() < app.topToastUntil) {
        ImVec2 ts = ImGui::CalcTextSize(app.topToastText.c_str());
        float padX = Sx(14.0f), padY = Sx(7.0f);
        float pillW = ts.x + padX * 2.0f;
        float pillH = ts.y + padY * 2.0f;
        float px = (static_cast<float>(g_panelW) - pillW) * 0.5f;
        float py = Sx(16.0f);
        const ActiveAccent acc = GetActiveAccent(app);
        bg->AddRectFilled(ImVec2(px, py), ImVec2(px + pillW, py + pillH), IM_COL32(16, 16, 20, 225), Sx(12.0f));
        bg->AddRect(ImVec2(px, py), ImVec2(px + pillW, py + pillH),
                    ImGui::ColorConvertFloat4ToU32(ImVec4(acc.color.x, acc.color.y, acc.color.z, 0.85f)),
                    Sx(12.0f), 0, 1.5f);
        bg->AddText(ImVec2(px + padX, py + padY), IM_COL32(245, 245, 250, 255), app.topToastText.c_str());
    }
}

static std::string UppercaseKeyLabel(const std::string& s) {
    if (s.size() == 1 && s[0] >= 'a' && s[0] <= 'z') {
        return std::string(1, static_cast<char>(s[0] - 'a' + 'A'));
    }
    auto cps = DecodeUtf8Codepoints(s);
    if (cps.size() == 1) {
        uint32_t cp = cps[0];
        if (cp >= 0x0430 && cp <= 0x044F) cp -= 0x20;      // а..я -> А..Я
        else if (cp == 0x0451) cp = 0x0401;                // ё -> Ё
        else if (cp == 0x00F1) cp = 0x00D1;                // ñ -> Ñ
        else if (cp == 0x00E7) cp = 0x00C7;                // ç -> Ç
        else return s;
        char u8[5] = {};
        if (cp < 0x800) {
            u8[0] = static_cast<char>(0xC0 | (cp >> 6));
            u8[1] = static_cast<char>(0x80 | (cp & 0x3F));
        }
        return u8;
    }
    return s;
}

// Helper: executes a BananaOS keyboard key action (shared by touch keycaps and physical X/Y/START shortcuts)
static void TriggerBananaKey(AppState& app, const char* key, const std::string& label) {
    if (std::strcmp(key, "SHFT") == 0) {
        app.shiftOn = !app.shiftOn;
    } else if (std::strcmp(key, "#+=") == 0) {
        app.kbLayer = KbLayer::Sym;
    } else if (std::strcmp(key, "áç") == 0) {
        app.kbLayer = (app.lang == Lang::Ru) ? KbLayer::Cyrillic : KbLayer::Accents;
    } else if (std::strcmp(key, "abc") == 0) {
        app.kbLayer = KbLayer::Alpha;
    } else if (std::strcmp(key, "абв") == 0) {
        app.kbLayer = KbLayer::Cyrillic;
    } else if (std::strcmp(key, "ёъэ") == 0) {
        app.kbLayer = (app.kbLayer == KbLayer::CyrillicExtra) ? KbLayer::Cyrillic : KbLayer::CyrillicExtra;
    } else if (app.showWelcome && app.welcomeStep == 2) {
        if (std::strcmp(key, "DEL") == 0) {
            PopLastUtf8Char(app.userName);
        } else if (std::strcmp(key, "SPACE") == 0) {
            if (app.userName.size() < 24) app.userName += ' ';
        } else if (std::strcmp(key, "DONE") == 0) {
            app.saveSettings();
            app.welcomeStep = 3;
            app.welcomeStepStartMs = SDL_GetTicks();
        } else if (app.userName.size() + label.size() <= 32) {
            app.userName += label;
            if (app.shiftOn) app.shiftOn = false;
        }
    } else if (app.editingProfileName) {
        if (std::strcmp(key, "DEL") == 0) {
            PopLastUtf8Char(app.userName);
        } else if (std::strcmp(key, "SPACE") == 0) {
            if (app.userName.size() < 24) app.userName += ' ';
        } else if (std::strcmp(key, "DONE") == 0) {
            app.saveSettings();
            app.editingProfileName = false;
            if (app.welcomeReturnAfterName) {
                app.welcomeReturnAfterName = false;
                app.showWelcome = true;
            } else {
                app.mode = DeckMode::Settings;
                app.settingsInCategory = true;
                app.settingsCatIdx = 2; // General
            }
        } else if (app.userName.size() + label.size() <= 32) {
            app.userName += label;
            if (app.shiftOn) app.shiftOn = false;
        }
    } else if (app.typeToPage) {
        if (std::strcmp(key, "DEL") == 0) app.dispatchKeySym(0xff08, 0);
        else if (std::strcmp(key, "SPACE") == 0) app.dispatchKeySym(0x0020, ' ');
        else if (std::strcmp(key, "DONE") == 0) {
            app.dispatchKeySym(0xff0d, '\r');
            if (app.trackpadAutoReturn) {
                app.trackpadMode = true;
                app.trackpadAutoReturn = false;
                app.markBottomDirty(3);
            }
        } else {
            app.sendUtf8ToPage(label);
            if (app.shiftOn) app.shiftOn = false;
        }
    } else {
        std::string cur = app.urlBuf;
        if (std::strcmp(key, "DEL") == 0) {
            PopLastUtf8Char(cur);
            std::snprintf(app.urlBuf, sizeof(app.urlBuf), "%s", cur.c_str());
        } else if (std::strcmp(key, "SPACE") == 0) {
            cur += ' ';
            std::snprintf(app.urlBuf, sizeof(app.urlBuf), "%s", cur.c_str());
        } else if (std::strcmp(key, "DONE") == 0) {
            app.navigate(app.urlBuf);
        } else {
            cur += label;
            std::snprintf(app.urlBuf, sizeof(app.urlBuf), "%s", cur.c_str());
            if (app.shiftOn) app.shiftOn = false;
        }
    }
    app.markBottomDirty(3);
}

static void DrawKeyboardGrid(AppState& app, float availW, float gridAvailH) {
    const auto& str = S(app.lang);
    static const char* kAlpha4[4][10] = {
        {"q","w","e","r","t","y","u","i","o","p"},
        {"a","s","d","f","g","h","j","k","l",";"},
        {"z","x","c","v","b","n","m",",",".","/"},
        {"SHFT","#+=","SPACE","DEL","DONE", nullptr, nullptr, nullptr, nullptr, nullptr}
    };
    static const char* kAlphaRuToggle4[4][10] = {
        {"q","w","e","r","t","y","u","i","o","p"},
        {"a","s","d","f","g","h","j","k","l","@"},
        {"z","x","c","v","b","n","m","-",".","/"},
        {"SHFT","абв","SPACE","DEL","DONE", nullptr, nullptr, nullptr, nullptr, nullptr}
    };
    static const char* kSym4[4][10] = {
        {"1","2","3","4","5","6","7","8","9","0"},
        {"@","#","$","%","&","*","-","_","=","+"},
        {"(",")","[","]","{","}","!","?",":","/"},
        {"SHFT","áç","SPACE","DEL","DONE", nullptr, nullptr, nullptr, nullptr, nullptr}
    };
    static const char* kAcc4[4][10] = {
        {"á","à","â","ã","é","ê","í","ó","ô","õ"},
        {"ú","ç","ñ","ü","¿","¡","Á","É","Í","Ó"},
        {"Ú","Ç","Ñ","Ü","Â","Ê","~","'","\"","\\"},
        {"SHFT","abc","SPACE","DEL","DONE", nullptr, nullptr, nullptr, nullptr, nullptr}
    };
    static const char* kCyr4[4][10] = {
        {"й","ц","у","к","е","н","г","ш","щ","з"},
        {"ф","ы","в","а","п","р","о","л","д","ж"},
        {"я","ч","с","м","и","т","ь","б","ю","ёъэ"},
        {"SHFT","#+=","SPACE","DEL","DONE", nullptr, nullptr, nullptr, nullptr, nullptr}
    };
    static const char* kCyrExtra4[4][10] = {
        {"х","ъ","э","ё","1","2","3","4","5","6"},
        {"7","8","9","0","@","-","_","?",",","."},
        {"!","(",")",":","/","\"","'","+","=","ёъэ"},
        {"SHFT","abc","SPACE","DEL","DONE", nullptr, nullptr, nullptr, nullptr, nullptr}
    };

    const float gapY = Sx(5.0f);
    const float gapX = Sx(5.0f);
    const float rowH = std::min(Sx(66.0f), std::floor((gridAvailH - gapY * 3.0f) / 4.0f));

    if (app.fontKeys) ImGui::PushFont(app.fontKeys);

    for (int r = 0; r < 4; ++r) {
        if (r > 0) ImGui::Dummy(ImVec2(0.0f, gapY - ImGui::GetStyle().ItemSpacing.y));
        int count = (r < 3) ? 10 : 5;
        float totalW = availW - gapX * (count - 1);

        for (int c = 0; c < count; ++c) {
            if (c > 0) ImGui::SameLine(0.0f, gapX);
            const char* key = nullptr;
            if (app.kbLayer == KbLayer::Alpha) key = (app.lang == Lang::Ru) ? kAlphaRuToggle4[r][c] : kAlpha4[r][c];
            else if (app.kbLayer == KbLayer::Sym) key = kSym4[r][c];
            else if (app.kbLayer == KbLayer::Cyrillic) key = kCyr4[r][c];
            else if (app.kbLayer == KbLayer::CyrillicExtra) key = kCyrExtra4[r][c];
            else key = kAcc4[r][c];
            if (!key) continue;

            float w = totalW / count;
            if (r == 3) {
                if (c == 0)      w = totalW * 0.175f;
                else if (c == 1) w = totalW * 0.175f;
                else if (c == 2) w = totalW * 0.310f;
                else if (c == 3) w = totalW * 0.135f;
                else             w = totalW * 0.205f;
            }

            std::string label = key;
            bool isAccent = false;
            bool allowRepeat = true;

            if (std::strcmp(key, "SHFT") == 0) {
                label = "Shift";
                allowRepeat = false;
                if (app.shiftOn) isAccent = true;
            } else if (std::strcmp(key, "DEL") == 0) {
                label = "Del";
            } else if (std::strcmp(key, "SPACE") == 0) {
                label = str.spaceKey;
            } else if (std::strcmp(key, "DONE") == 0) {
                label = (app.showWelcome && app.welcomeStep == 2)
                            ? Tr(app.lang, "OK", "OK", "OK", "ОК", "OK", "OK")
                            : (app.editingProfileName
                                   ? str.saveNameBtn
                                   : (app.typeToPage ? str.sendBtn : Tr(app.lang, "Ir", "Done", "Ir", "ОК", "OK", "OK")));
                allowRepeat = false;
                if (!app.typeToPage || app.editingProfileName || (app.showWelcome && app.welcomeStep == 2)) isAccent = true;
            } else if (std::strcmp(key, "#+=") == 0) {
                label = "123";
                allowRepeat = false;
            } else if (std::strcmp(key, "abc") == 0) {
                label = "ABC";
                isAccent = true;
                allowRepeat = false;
            } else if (std::strcmp(key, "абв") == 0) {
                label = "РУС";
                isAccent = true;
                allowRepeat = false;
            } else if (std::strcmp(key, "ёъэ") == 0) {
                label = (app.kbLayer == KbLayer::CyrillicExtra) ? "йцу" : "хъё";
                isAccent = (app.kbLayer == KbLayer::CyrillicExtra);
                allowRepeat = false;
            } else if (std::strcmp(key, "áç") == 0) {
                label = (app.lang == Lang::Ru) ? "РУС" : ((app.lang == Lang::Es) ? "ñ¿¡" : "áç");
                isAccent = true;
                allowRepeat = false;
            } else if (app.shiftOn && (app.kbLayer == KbLayer::Alpha || app.kbLayer == KbLayer::Cyrillic || app.kbLayer == KbLayer::CyrillicExtra)) {
                label = UppercaseKeyLabel(label);
            }

            bool useSmallFont = (DecodeUtf8Codepoints(label).size() > 1);
            if (useSmallFont && app.fontRegular) ImGui::PushFont(app.fontRegular);

            ImGui::PushID(r * 16 + c);
            if (DrawGlassButton(app, label.c_str(), ImVec2(w, rowH),
                                isAccent ? BtnStyle::Primary : BtnStyle::Secondary, allowRepeat)) {
                TriggerBananaKey(app, key, label);
            }
            ImGui::PopID();

            if (useSmallFont && app.fontRegular) ImGui::PopFont();
        }
    }

    if (app.fontKeys) ImGui::PopFont();
}

void DrawKeyboard(AppState& app) {
    const auto& str = S(app.lang);
    const ActiveAccent acc = GetActiveAccent(app);
    const BananaPalette pal = GetEffectivePalette(app);
    WebTab* tab = app.currentTab();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float availW = ImGui::GetContentRegionAvail().x;

    // 1. Input box only when editing profile name from Settings (URL bar lives in Row 1 of BottomScreen)
    if (app.editingProfileName) {
        const float boxH = Sx(38.0f);
        ImVec2 bMin = ImGui::GetCursorScreenPos();
        ImVec2 bMax(bMin.x + availW, bMin.y + boxH);

        dl->AddRect(
            ImVec2(bMin.x - Sx(1.5f), bMin.y - Sx(1.5f)),
            ImVec2(bMax.x + Sx(1.5f), bMax.y + Sx(1.5f)),
            ImGui::ColorConvertFloat4ToU32(acc.color), Sx(10.5f), 0, Sx(2.0f)
        );
        DrawBananaBox(dl, bMin, bMax, Sx(9.0f), pal.panelBand, pal.panelBody, pal.panelLow,
                      acc.color, pal.shadow, 2.0f);

        float curX = bMin.x + Sx(11.0f);
        bool blinkOn = ((SDL_GetTicks() / 520) % 2) == 0;
        ImU32 blockCol = ImGui::ColorConvertFloat4ToU32(blinkOn ? acc.color : MixColor(acc.color, pal.panelBody, 0.55f));
        dl->AddRectFilled(
            ImVec2(curX, bMin.y + Sx(8.0f)),
            ImVec2(curX + Sx(6.5f), bMax.y - Sx(8.0f)),
            blockCol, Sx(1.0f)
        );
        curX += Sx(12.0f);

        std::string dispText = app.userName.empty()
                                   ? std::string(Tr(app.lang, "Digite um nome...", "Type a name...", "Escribe un nombre...", "Введите имя...", "Entrez un nom...", "Namen eingeben..."))
                                   : app.userName;
        bool isPlaceholder = app.userName.empty();
        ImFont* fR = app.fontRegular ? app.fontRegular : ImGui::GetFont();
        float fSz = Sx(16.5f);
        ImVec2 ts = fR->CalcTextSizeA(fSz, FLT_MAX, 0.0f, dispText.c_str());
        dl->AddText(fR, fSz, ImVec2(curX, bMin.y + (boxH - ts.y) * 0.5f - Sx(0.5f)),
                    ImGui::ColorConvertFloat4ToU32(isPlaceholder ? pal.muted : pal.ink), dispText.c_str());

        ImGui::Dummy(ImVec2(availW, boxH));
    }

    const float footerH = Sx(32.0f);
    const float gridAvailH = std::max(Sx(150.0f), ImGui::GetContentRegionAvail().y - footerH - Sx(10.0f));
    DrawKeyboardGrid(app, availW, gridAvailH);

    // 3. Bottom BananaOS Controller Hint Strip (always fits cleanly above bottom edge)
    const float gridBottomY = ImGui::GetCursorPosY();
    const float targetFooterY = std::max(gridBottomY + Sx(4.0f),
                                         ImGui::GetWindowHeight() - footerH - ImGui::GetStyle().WindowPadding.y);
    ImGui::SetCursorPosY(targetFooterY);
    const float rowMaxX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    const char* backTxt = Tr(app.lang, "Voltar", "Back", "Atrás", "Назад", "Retour", "Zurück");
    const char* cfgTxt  = Tr(app.lang, "Config.", "Settings", "Ajustes", "Настр.", "Réglages", "Einst.");
    if (app.editingProfileName) {
        if (DrawBananaHintChip(app, "##bh_cancel", "B", backTxt, footerH)) {
            app.userName = app.userNameBackup;
            app.editingProfileName = false;
            app.mode = DeckMode::Settings;
            app.settingsInCategory = true;
            app.settingsCatIdx = 2;
        }
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (DrawBananaHintChip(app, "##bh_shft", "X", "Shift", footerH, app.shiftOn)) {
            app.shiftOn = !app.shiftOn;
        }
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (DrawBananaHintChip(app, "##bh_spc", "Y", str.spaceKey, footerH)) {
            TriggerBananaKey(app, "SPACE", " ");
        }
        float doneChipW = Sx(126.0f);
        ImGui::SameLine(std::max(ImGui::GetCursorPosX() + Sx(8.0f), rowMaxX - doneChipW));
        if (DrawBananaHintChip(app, "##bh_save", "START", str.saveNameBtn, footerH, true)) {
            TriggerBananaKey(app, "DONE", "");
        }
    } else if (!app.typeToPage) {
        if (DrawBananaHintChip(app, "##bh_page", "B", str.typingPage, footerH)) {
            app.typeToPage = true;
            app.markBottomDirty(3);
        }
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (DrawBananaHintChip(app, "##bh_shft2", "X", "Shift", footerH, app.shiftOn)) {
            app.shiftOn = !app.shiftOn;
        }
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (DrawBananaHintChip(app, "##bh_spc2", "Y", str.spaceKey, footerH)) {
            TriggerBananaKey(app, "SPACE", " ");
        }
        float cfgChipW = Sx(134.0f);
        ImGui::SameLine(std::max(ImGui::GetCursorPosX() + Sx(6.0f), rowMaxX - cfgChipW));
        if (DrawBananaHintChip(app, "##bh_cfg", "START", cfgTxt, footerH)) {
            app.mode = DeckMode::Settings;
            app.settingsInCategory = false;
        }
    } else {
        if (DrawBananaHintChip(app, "##bh_back", "B", backTxt, footerH)) {
            if (app.isFullscreen) {
                app.exitFullscreenNow();
            } else if (tab->webView && webkit_web_view_can_go_back(tab->webView)) {
                webkit_web_view_go_back(tab->webView);
            }
        }
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (DrawBananaHintChip(app, "##bh_fs", "X",
                               app.isFullscreen ? str.exitFsBtn : str.enterFsBtn,
                               footerH, app.isFullscreen)) {
            app.toggleFullscreenNow();
        }
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (DrawBananaHintChip(app, "##bh_play", "Y", "Play/Pause", footerH)) {
            app.runPageJs("(()=>{var v=document.querySelector('video');if(!v)return;if(v.paused)v.play();else v.pause();})();");
        }
        float cfgChipW = Sx(134.0f);
        ImGui::SameLine(std::max(ImGui::GetCursorPosX() + Sx(6.0f), rowMaxX - cfgChipW));
        if (DrawBananaHintChip(app, "##bh_cfg2", "START", cfgTxt, footerH)) {
            app.mode = DeckMode::Settings;
            app.settingsInCategory = false;
        }
    }
}

void DrawTrackpad(AppState& app) {
    const auto& str = S(app.lang);
    const ActiveAccent acc = GetActiveAccent(app);
    const BananaPalette pal = GetEffectivePalette(app);
    WebTab* tab = app.currentTab();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const float availW = ImGui::GetContentRegionAvail().x;
    const float footerH = Sx(32.0f);
    const float targetFooterY = ImGui::GetWindowHeight() - footerH - ImGui::GetStyle().WindowPadding.y;
    const float areaH = std::max(Sx(150.0f), targetFooterY - ImGui::GetCursorPosY() - Sx(8.0f));
    const float gap = Sx(8.0f);
    const float sideW = Sx(124.0f);
    const float padW = std::max(Sx(180.0f), availW - sideW - gap);

    ImVec2 padMin = ImGui::GetCursorScreenPos();
    ImVec2 padMax(padMin.x + padW, padMin.y + areaH);

    // 1. Tactile BananaOS Trackpad Surface (drag to move top cursor, tap to left-click)
    DrawBananaBox(dl, padMin, padMax, Sx(12.0f), pal.panelBand, pal.panelBody, pal.panelLow,
                  pal.edge, pal.shadow, 2.2f);

    // Subtle touch surface inner guide dots
    const ImU32 dotCol = ImGui::ColorConvertFloat4ToU32(MixColor(pal.panelBody, pal.muted, 0.35f));
    const float padInset = Sx(22.0f);
    for (int gy = 0; gy < 4; ++gy) {
        float py = padMin.y + padInset + (areaH - padInset * 2.0f) * (gy / 3.0f);
        for (int gx = 0; gx < 6; ++gx) {
            float px = padMin.x + padInset + (padW - padInset * 2.0f) * (gx / 5.0f);
            dl->AddCircleFilled(ImVec2(px, py), Sx(1.6f), dotCol);
        }
    }

    const char* tpHint = Tr(app.lang,
                            "Trackpad  •  Arraste para mover  •  Toque para clicar",
                            "Trackpad  •  Drag to move  •  Tap to click",
                            "Trackpad  •  Arrastra para mover  •  Toca para clic",
                            "Трекпад  •  Тяните для курсора  •  Нажмите для клика",
                            "Trackpad  •  Glissez pour bouger  •  Touchez pour clic",
                            "Trackpad  •  Ziehen zum Bewegen  •  Tippen für Klick");
    ImFont* fR = app.fontRegular ? app.fontRegular : ImGui::GetFont();
    float hSz = Sx(15.0f);
    ImVec2 hTs = fR->CalcTextSizeA(hSz, FLT_MAX, 0.0f, tpHint);
    dl->AddText(fR, hSz, ImVec2(padMin.x + (padW - hTs.x) * 0.5f, padMax.y - hTs.y - Sx(10.0f)),
                ImGui::ColorConvertFloat4ToU32(pal.muted), tpHint);

    ImGui::InvisibleButton("##banana_trackpad", ImVec2(padW, areaH));
    ImGuiIO& io = ImGui::GetIO();
    bool tpHovered = ImGui::IsItemHovered();
    bool tpHeld = ImGui::IsItemActive();

    if (tpHovered && ImGui::IsMouseClicked(0)) {
        app.tpActive = true;
        app.tpDragged = false;
        app.tpStartX = io.MousePos.x;
        app.tpStartY = io.MousePos.y;
        app.tpLastX = io.MousePos.x;
        app.tpLastY = io.MousePos.y;
        if (!app.cursorInitialized) {
            app.cursorX = g_panelW * 0.5f;
            app.cursorY = g_panelH * 0.5f;
            app.cursorInitialized = true;
        }
        app.cursorVisible = true;
        app.cursorLastMoveMs = SDL_GetTicks();
    } else if (app.tpActive && tpHeld && io.MouseDown[0]) {
        float dx = io.MousePos.x - app.tpLastX;
        float dy = io.MousePos.y - app.tpLastY;
        float totalDist = std::hypot(io.MousePos.x - app.tpStartX, io.MousePos.y - app.tpStartY);
        if (!app.tpDragged && totalDist > Sx(9.0f)) {
            app.tpDragged = true;
        }
        if (app.tpDragged && (std::abs(dx) >= 0.3f || std::abs(dy) >= 0.3f)) {
            const float sens = 1.45f;
            DispatchTopCursorMove(app, app.cursorX + dx * sens, app.cursorY + dy * sens);
        }
        app.tpLastX = io.MousePos.x;
        app.tpLastY = io.MousePos.y;
    } else if (app.tpActive && !io.MouseDown[0]) {
        if (!app.tpDragged) {
            DispatchTopCursorClick(app, true, 1, 0);
            DispatchTopCursorClick(app, false, 1, 28);
        }
        app.tpActive = false;
        app.tpDragged = false;
    }

    // 2. Right Controls Column: Continuous Touch Scroll Strip + Zoom + Primary Click
    const float sideX = padMax.x + gap;
    const float btnGap = Sx(6.0f);
    const float btnH = std::floor((areaH - btnGap * 3.0f) / 4.0f);
    const float y0 = padMin.y;
    const float stripH = btnH * 2.0f + btnGap;
    const float y2 = y0 + stripH + btnGap;
    const float y3 = y2 + btnH + btnGap;
    const float h3 = std::max(btnH, padMax.y - y3);

    // Continuous Touch Scroll Strip (drag smoothly with kinetic inertia, or tap top/bottom half)
    ImVec2 stMin(sideX, y0);
    ImVec2 stMax(sideX + sideW, y0 + stripH);
    DrawBananaBox(dl, stMin, stMax, Sx(10.0f), pal.panelBand, pal.panelBody, pal.panelLow,
                  app.tpScrollActive ? acc.color : pal.edge, pal.shadow, 2.0f);
    {
        ImU32 gripCol = ImGui::ColorConvertFloat4ToU32(MixColor(pal.panelBody, pal.muted, 0.55f));
        ImU32 arrowCol = ImGui::ColorConvertFloat4ToU32(pal.muted);
        float cx = sideX + sideW * 0.5f;
        float cy = y0 + stripH * 0.5f;
        float aSz = Sx(13.0f);
        ImVec2 uSz = fR->CalcTextSizeA(aSz, FLT_MAX, 0.0f, "▲");
        ImVec2 dSz = fR->CalcTextSizeA(aSz, FLT_MAX, 0.0f, "▼");
        dl->AddText(fR, aSz, ImVec2(cx - uSz.x * 0.5f, y0 + Sx(8.0f)), arrowCol, "▲");
        dl->AddText(fR, aSz, ImVec2(cx - dSz.x * 0.5f, stMax.y - dSz.y - Sx(8.0f)), arrowCol, "▼");
        for (int gi = -2; gi <= 2; ++gi) {
            float gy = cy + gi * Sx(7.0f);
            float halfL = (gi == 0) ? Sx(22.0f) : Sx(14.0f);
            dl->AddLine(ImVec2(cx - halfL, gy), ImVec2(cx + halfL, gy), gripCol, Sx(2.0f));
        }
    }
    ImGui::SetCursorScreenPos(stMin);
    ImGui::InvisibleButton("##banana_scroll_strip", ImVec2(sideW, stripH));
    bool stHovered = ImGui::IsItemHovered();
    bool stHeld = ImGui::IsItemActive();
    static float s_stripStartY = 0.0f;
    static bool s_stripDragged = false;
    if (stHovered && ImGui::IsMouseClicked(0)) {
        app.tpScrollActive = true;
        s_stripDragged = false;
        s_stripStartY = io.MousePos.y;
        app.tpScrollLastY = io.MousePos.y;
        app.scrollVelY = 0.0f;
        app.pendingScrollX = static_cast<int>(app.cursorX);
        app.pendingScrollY = static_cast<int>(app.cursorY);
    } else if (app.tpScrollActive && stHeld && io.MouseDown[0]) {
        float dy = io.MousePos.y - app.tpScrollLastY;
        if (!s_stripDragged && std::abs(io.MousePos.y - s_stripStartY) > Sx(6.0f)) {
            s_stripDragged = true;
        }
        if (s_stripDragged && std::abs(dy) >= 0.4f) {
            double sy = static_cast<double>(dy) * (2.6 / std::max(0.5f, g_uiScale));
            app.pendingScrollDy += sy;
            app.pendingScrollX = static_cast<int>(app.cursorX);
            app.pendingScrollY = static_cast<int>(app.cursorY);
            app.scrollVelY = std::clamp(app.scrollVelY * 0.45f + static_cast<float>(sy) * 0.55f, -58.0f, 58.0f);
        }
        app.tpScrollLastY = io.MousePos.y;
    } else if (app.tpScrollActive && !io.MouseDown[0]) {
        if (!s_stripDragged) {
            bool topHalf = (s_stripStartY < y0 + stripH * 0.5f);
            app.dispatchSmoothScroll(0.0, topHalf ? 120.0 : -120.0,
                                     static_cast<int>(app.cursorX), static_cast<int>(app.cursorY));
        }
        app.tpScrollActive = false;
        s_stripDragged = false;
    }

    ImGui::SetCursorScreenPos(ImVec2(sideX, y2));
    {
        float halfW = (sideW - Sx(5.0f)) * 0.5f;
        if (DrawGlassButton(app, "−##tp_zm", ImVec2(halfW, btnH), BtnStyle::Secondary)) {
            app.queueZoomChange(tab->zoomPct - 10, false);
        }
        ImGui::SameLine(0.0f, Sx(5.0f));
        if (DrawGlassButton(app, "+##tp_zp", ImVec2(halfW, btnH), BtnStyle::Secondary)) {
            app.queueZoomChange(tab->zoomPct + 10, false);
        }
    }

    ImGui::SetCursorScreenPos(ImVec2(sideX, y3));
    if (DrawGlassButton(app, Tr(app.lang, "Clique##tp_clk", "Click##tp_clk", "Clic##tp_clk", "Клик##tp_clk", "Clic##tp_clk", "Klick##tp_clk"), ImVec2(sideW, h3), BtnStyle::Primary)) {
        DispatchTopCursorClick(app, true, 1, 0);
        DispatchTopCursorClick(app, false, 1, 28);
    }

    // 3. Bottom BananaOS Controller Hint Strip (exact same Y position as Keyboard mode!)
    ImGui::SetCursorPos(ImVec2(ImGui::GetStyle().WindowPadding.x, targetFooterY));
    const float rowMaxX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    if (DrawBananaHintChip(app, "##tp_back", "B", Tr(app.lang, "Voltar", "Back", "Atrás", "Назад", "Retour", "Zurück"), footerH)) {
        if (app.isFullscreen) app.exitFullscreenNow();
        else if (tab->webView && webkit_web_view_can_go_back(tab->webView)) webkit_web_view_go_back(tab->webView);
    }
    ImGui::SameLine(0.0f, Sx(6.0f));
    if (DrawBananaHintChip(app, "##tp_fs", "X", app.isFullscreen ? str.exitFsBtn : str.enterFsBtn, footerH, app.isFullscreen)) {
        app.toggleFullscreenNow();
    }
    ImGui::SameLine(0.0f, Sx(6.0f));
    if (DrawBananaHintChip(app, "##tp_play", "Y", "Play/Pause", footerH)) {
        app.runPageJs("(()=>{var v=document.querySelector('video');if(!v)return;if(v.paused)v.play();else v.pause();})();");
    }
    float cfgChipW = Sx(134.0f);
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + Sx(6.0f), rowMaxX - cfgChipW));
    if (DrawBananaHintChip(app, "##tp_cfg", "START", Tr(app.lang, "Config.", "Settings", "Ajustes", "Настр.", "Réglages", "Einst."), footerH)) {
        app.mode = DeckMode::Settings;
        app.settingsInCategory = false;
    }
}

// Draws the BananaOS beveled header box ("Display & sound          01 / 11")
static void DrawBananaMenuHeader(AppState& app, const char* title, int oneBasedIdx, int totalCount) {
    const BananaPalette pal = GetEffectivePalette(app);
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = Sx(42.0f);
    ImVec2 pMin = ImGui::GetCursorScreenPos();
    ImVec2 pMax(pMin.x + w, pMin.y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    DrawBananaBox(dl, pMin, pMax, h * 0.5f, pal.panelBand, pal.panelBody, pal.panelLow, pal.edge, pal.shadow, 1.4f);

    ImFont* fB = app.fontBold ? app.fontBold : ImGui::GetFont();
    ImFont* fR = app.fontRegular ? app.fontRegular : ImGui::GetFont();
    ImVec2 tSz = fB->CalcTextSizeA(Sx(19.5f), FLT_MAX, 0.0f, title);
    dl->AddText(fB, Sx(19.5f), ImVec2(pMin.x + Sx(20.0f), pMin.y + (h - tSz.y) * 0.5f),
                ImGui::ColorConvertFloat4ToU32(pal.ink), title);

    if (totalCount > 0) {
        char cbuf[24];
        std::snprintf(cbuf, sizeof(cbuf), "%02d / %02d", std::clamp(oneBasedIdx, 1, totalCount), totalCount);
        ImVec2 cSz = fR->CalcTextSizeA(Sx(16.0f), FLT_MAX, 0.0f, cbuf);
        dl->AddText(fR, Sx(16.0f), ImVec2(pMax.x - cSz.x - Sx(20.0f), pMin.y + (h - cSz.y) * 0.5f),
                    ImGui::ColorConvertFloat4ToU32(pal.muted), cbuf);
    }
    ImGui::Dummy(ImVec2(w, h));
}

// Draws a BananaOS toggle switch pill (green/accent when ON, muted when OFF)
static void DrawBananaToggleSwitch(ImDrawList* dl, ImVec2 centerRight, float h, bool isOn, bool rowSelected,
                                   const BananaPalette& pal, const ActiveAccent& acc) {
    float swW = Sx(52.0f);
    float swH = Sx(28.0f);
    ImVec2 pMin(centerRight.x - swW, centerRight.y - swH * 0.5f);
    ImVec2 pMax(centerRight.x, centerRight.y + swH * 0.5f);
    float r = swH * 0.5f;
    ImU32 trackCol = isOn
        ? (rowSelected ? IM_COL32(52, 199, 89, 255) : IM_COL32(48, 186, 84, 255))
        : ImGui::ColorConvertFloat4ToU32(MixColor(pal.panelLow, pal.muted, 0.25f));
    dl->AddRectFilled(pMin, pMax, trackCol, r);
    dl->AddRect(pMin, pMax, IM_COL32(0, 0, 0, 45), r, 0, 1.2f);
    float knobR = swH * 0.39f;
    float knobX = isOn ? (pMax.x - r) : (pMin.x + r);
    dl->AddCircleFilled(ImVec2(knobX, centerRight.y + Sx(1.0f)), knobR, IM_COL32(0, 0, 0, 50), 16);
    dl->AddCircleFilled(ImVec2(knobX, centerRight.y), knobR, IM_COL32(252, 253, 255, 255), 16);
    (void)h;
    (void)acc;
}

// Draws one full-width BananaOS beveled option row ("Volume            ◀ 50% ▶" or toggle switch)
static int DrawBananaOptionRow(AppState& app, int idx, int& selectedIdx, const char* id,
                               const char* leftLabel, const char* rightValue, bool showArrows, bool scrollToSelected,
                               int toggleState = -1) {
    const BananaPalette pal = GetEffectivePalette(app);
    const ActiveAccent acc = GetActiveAccent(app);
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = Sx(45.0f);
    ImVec2 pMin = ImGui::GetCursorScreenPos();
    ImVec2 pMax(pMin.x + w, pMin.y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
    bool held = ImGui::IsItemActive();
    int action = 0;

    if (clicked) {
        selectedIdx = idx;
        float mx = ImGui::GetIO().MousePos.x;
        if (toggleState < 0 && showArrows && mx >= pMax.x - Sx(170.0f) && mx < pMax.x - Sx(90.0f)) {
            action = -1;
        } else {
            action = +1;
        }
    }

    const bool sel = (idx == selectedIdx);
    if (sel && scrollToSelected) {
        ImGui::SetScrollHereY(0.5f);
    }

    ImVec4 body = sel ? acc.color : pal.panelBody;
    ImVec4 band = sel ? MixColor(acc.color, ImVec4(1, 1, 1, 1), 0.24f) : pal.panelBand;
    ImVec4 low  = sel ? MixColor(acc.color, ImVec4(0, 0, 0, 1), 0.32f) : pal.panelLow;
    if (held) std::swap(band, low);

    DrawBananaBox(dl, pMin, pMax, h * 0.5f, band, body, low, pal.edge, pal.shadow, sel ? 1.6f : 1.3f);

    ImVec4 txtCol = sel ? acc.textOnAccent : pal.ink;
    ImVec4 valCol = sel ? acc.textOnAccent : pal.muted;
    ImFont* fL = sel && app.fontBold ? app.fontBold : (app.fontRegular ? app.fontRegular : ImGui::GetFont());
    ImFont* fV = app.fontBold ? app.fontBold : fL;
    float lSz = Sx(18.5f);

    ImVec2 ltSz = fL->CalcTextSizeA(lSz, FLT_MAX, 0.0f, leftLabel);
    dl->AddText(fL, lSz, ImVec2(pMin.x + Sx(20.0f), pMin.y + (h - ltSz.y) * 0.5f),
                ImGui::ColorConvertFloat4ToU32(txtCol), leftLabel);

    if (toggleState >= 0) {
        DrawBananaToggleSwitch(dl, ImVec2(pMax.x - Sx(18.0f), pMin.y + h * 0.5f), h, toggleState != 0, sel, pal, acc);
    } else if (rightValue && rightValue[0]) {
        char vbuf[128];
        if (showArrows) std::snprintf(vbuf, sizeof(vbuf), "◀  %s  ▶", rightValue);
        else            std::snprintf(vbuf, sizeof(vbuf), "%s", rightValue);
        ImVec2 vtSz = fV->CalcTextSizeA(lSz, FLT_MAX, 0.0f, vbuf);
        dl->AddText(fV, lSz, ImVec2(pMax.x - vtSz.x - Sx(20.0f), pMin.y + (h - vtSz.y) * 0.5f),
                    ImGui::ColorConvertFloat4ToU32(valCol), vbuf);
    }
    return action;
}

void DrawLibrary(AppState& app) {
    const auto& str = S(app.lang);
    const BananaPalette pal = GetEffectivePalette(app);
    const ActiveAccent acc = GetActiveAccent(app);
    WebTab* tab = app.currentTab();

    const float subW = (ImGui::GetContentRegionAvail().x - Sx(12.0f)) / 3.0f;
    const float topH = Sx(38.0f);
    auto subBtn = [&](const char* lbl, LibrarySubTab st) {
        bool active = (app.libSub == st);
        if (DrawGlassButton(app, lbl, ImVec2(subW, topH), active ? BtnStyle::Primary : BtnStyle::Secondary)) {
            app.libSub = st;
            app.libRowIdx = 0;
        }
    };
    subBtn(str.subBookmarks, LibrarySubTab::Bookmarks);
    ImGui::SameLine(0.0f, Sx(6.0f));
    subBtn(str.subHistory, LibrarySubTab::History);
    ImGui::SameLine(0.0f, Sx(6.0f));
    subBtn(str.subDownloads, LibrarySubTab::Downloads);

    int itemCount = 0;
    if (app.libSub == LibrarySubTab::Bookmarks) itemCount = static_cast<int>(app.bookmarks.size());
    else if (app.libSub == LibrarySubTab::History) itemCount = static_cast<int>(app.history.size());
    else itemCount = static_cast<int>(app.downloads.size());

    bool scrollSel = false;
    if (app.menuNavDelta != 0 && itemCount > 0) {
        app.libRowIdx = (app.libRowIdx + app.menuNavDelta + itemCount) % itemCount;
        app.menuNavDelta = 0;
        scrollSel = true;
    } else {
        app.menuNavDelta = 0;
    }
    if (app.menuValDelta != 0) {
        int nextTab = (static_cast<int>(app.libSub) + app.menuValDelta + 3) % 3;
        app.libSub = static_cast<LibrarySubTab>(nextTab);
        app.libRowIdx = 0;
        app.menuValDelta = 0;
    }
    if (itemCount > 0) app.libRowIdx = std::clamp(app.libRowIdx, 0, itemCount - 1);
    else app.libRowIdx = 0;

    const float footerH = Sx(36.0f);
    const float listH = std::max(Sx(100.0f), ImGui::GetContentRegionAvail().y - footerH - Sx(8.0f));

    ImGui::BeginChild("LibContent", ImVec2(0, listH), false);
    HandleTouchDragScroll(app, true, false);

    if (app.libSub == LibrarySubTab::Bookmarks) {
        if (app.bookmarks.empty()) {
            ImGui::Dummy(ImVec2(0, Sx(12.0f)));
            ImGui::TextDisabled("%s", str.noBookmarks);
        } else {
            int removeIdx = -1;
            const float gapY = Sx(8.0f);
            const float fullW = ImGui::GetContentRegionAvail().x;
            const float rowH = Sx(70.0f);
            const float btnH = Sx(42.0f);
            const float btnGap = Sx(6.0f);
            const float delW = Sx(44.0f);
            const float rdW  = Sx(82.0f);
            const float uaW  = Sx(66.0f);
            const float jsW  = Sx(72.0f);
            const float favSz = Sx(38.0f);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImFont* fTitle = app.fontBold ? app.fontBold : (app.fontRegular ? app.fontRegular : ImGui::GetFont());
            ImFont* fDom = app.fontRegular ? app.fontRegular : ImGui::GetFont();
            const char* rdShort = Tr(app.lang, "Leitura", "Reader", "Lectura", "Чтение", "Lecture", "Lesen");

            auto cycleBmUa = [&](size_t idx) {
                auto& bm = app.bookmarks[idx];
                int next = (static_cast<int>(bm.uaMode) + 1) % 3;
                bm.uaMode = static_cast<BookmarkUaMode>(next);
                app.saveBookmarks();
            };

            auto toggleBmReader = [&](size_t idx) {
                auto& bm = app.bookmarks[idx];
                bm.autoReader = !bm.autoReader;
                app.saveBookmarks();
            };

            auto toggleBmJs = [&](size_t idx) {
                auto& bm = app.bookmarks[idx];
                bm.noJs = !bm.noJs;
                app.saveBookmarks();
            };

            for (size_t i = 0; i < app.bookmarks.size(); ++i) {
                if (i > 0) ImGui::Dummy(ImVec2(0.0f, gapY - ImGui::GetStyle().ItemSpacing.y));

                ImGui::PushID(static_cast<int>(i));
                bool sel = (static_cast<int>(i) == app.libRowIdx);
                if (sel && scrollSel) ImGui::SetScrollHereY(0.5f);

                ImVec2 pos = ImGui::GetCursorScreenPos();
                ImVec2 pMax(pos.x + fullW, pos.y + rowH);

                // Vertically centered right-side action buttons: [AUTO/MOB/PC] [LEIT/READ] [✕]
                const float btnY = pos.y + (rowH - btnH) * 0.5f;
                ImVec2 delMin(pMax.x - delW - Sx(10.0f), btnY);
                ImVec2 delMax(delMin.x + delW, btnY + btnH);
                ImVec2 rdMin(delMin.x - rdW - btnGap, btnY);
                ImVec2 rdMax(rdMin.x + rdW, btnY + btnH);
                ImVec2 uaMin(rdMin.x - uaW - btnGap, btnY);
                ImVec2 uaMax(uaMin.x + uaW, btnY + btnH);
                ImVec2 jsMin(uaMin.x - jsW - btnGap, btnY);
                ImVec2 jsMax(jsMin.x + jsW, btnY + btnH);

                bool clicked = ImGui::InvisibleButton("##bm_row", ImVec2(fullW, rowH));
                bool held = ImGui::IsItemActive();

                ImVec4 body = sel ? acc.color : pal.panelBody;
                ImVec4 band = sel ? MixColor(acc.color, ImVec4(1, 1, 1, 1), 0.24f) : pal.panelBand;
                ImVec4 low  = sel ? MixColor(acc.color, ImVec4(0, 0, 0, 1), 0.32f) : pal.panelLow;
                if (held) std::swap(band, low);

                DrawBananaBox(dl, pos, pMax, Sx(10.0f), band, body, low, pal.edge, pal.shadow, sel ? 2.3f : 2.0f);

                // Left Favicon (centered vertically)
                DrawFaviconAt(app, dl, app.bookmarks[i].url,
                              ImVec2(pos.x + Sx(12.0f), pos.y + (rowH - favSz) * 0.5f), favSz);

                // Helper to draw a comfortable pill button inside the row
                auto drawActionBtn = [&](ImVec2 bMin, ImVec2 bMax, const char* label, float fontSize, bool active) {
                    ImVec4 bBody = active ? acc.color : pal.keyBody;
                    ImVec4 bBand = active ? MixColor(acc.color, ImVec4(1, 1, 1, 1), 0.24f) : pal.keyBand;
                    ImVec4 bLow  = active ? MixColor(acc.color, ImVec4(0, 0, 0, 1), 0.32f) : pal.keyLow;
                    if (sel && active) {
                        bBody = pal.keyBody; bBand = pal.keyBand; bLow = pal.keyLow;
                    }
                    DrawBananaBox(dl, bMin, bMax, Sx(8.0f), bBand, bBody, bLow,
                                  pal.edge, ImVec4(0, 0, 0, 0), active ? 1.8f : 1.5f);
                    ImVec2 ts = fTitle->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, label);
                    ImU32 col = ImGui::ColorConvertFloat4ToU32((active && !sel) ? acc.textOnAccent : pal.ink);
                    dl->AddText(fTitle, fontSize,
                                ImVec2(bMin.x + (bMax.x - bMin.x - ts.x) * 0.5f,
                                       bMin.y + (bMax.y - bMin.y - ts.y) * 0.5f - Sx(0.5f)),
                                col, label);
                };

                const BookmarkUaMode um = app.bookmarks[i].uaMode;
                const char* uaShort = (um == BookmarkUaMode::Mobile) ? "MOB"
                                    : ((um == BookmarkUaMode::Desktop) ? "PC" : "AUTO");
                drawActionBtn(jsMin, jsMax, app.bookmarks[i].noJs ? "JS OFF" : "JS ON", Sx(15.0f), app.bookmarks[i].noJs);
                drawActionBtn(uaMin, uaMax, uaShort, Sx(16.0f), um != BookmarkUaMode::Default);
                drawActionBtn(rdMin, rdMax, rdShort, Sx(16.0f), app.bookmarks[i].autoReader);
                drawActionBtn(delMin, delMax, "", Sx(17.5f), false);
                {
                    ImVec2 c((delMin.x + delMax.x) * 0.5f, (delMin.y + delMax.y) * 0.5f);
                    float r = Sx(5.5f);
                    ImU32 xCol = ImGui::ColorConvertFloat4ToU32(pal.ink);
                    dl->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), xCol, Sx(2.2f));
                    dl->AddLine(ImVec2(c.x + r, c.y - r), ImVec2(c.x - r, c.y + r), xCol, Sx(2.2f));
                }

                // Title + Domain in generous left-middle area
                ImU32 tCol = ImGui::ColorConvertFloat4ToU32(sel ? acc.textOnAccent : pal.ink);
                ImU32 dCol = ImGui::ColorConvertFloat4ToU32(sel ? acc.textOnAccent : pal.muted);
                const float textLeft = pos.x + Sx(12.0f) + favSz + Sx(12.0f);
                const float textRight = jsMin.x - Sx(10.0f);
                std::string titleTxt = TruncateUtf8(app.bookmarks[i].title, 30);
                std::string domTxt = TruncateUtf8(ExtractDomain(app.bookmarks[i].url), 34);

                dl->PushClipRect(ImVec2(textLeft, pos.y + Sx(6.0f)),
                                 ImVec2(std::max(textLeft + Sx(20.0f), textRight), pMax.y - Sx(6.0f)), true);
                dl->AddText(fTitle, Sx(17.5f), ImVec2(textLeft, pos.y + Sx(12.0f)), tCol, titleTxt.c_str());
                dl->AddText(fDom, Sx(13.5f), ImVec2(textLeft, pos.y + Sx(38.0f)), dCol, domTxt.c_str());
                dl->PopClipRect();

                if (clicked) {
                    ImVec2 mp = ImGui::GetIO().MousePos;
                    if (mp.x >= delMin.x - Sx(3.0f) && mp.x <= delMax.x + Sx(4.0f) &&
                        mp.y >= delMin.y - Sx(4.0f) && mp.y <= delMax.y + Sx(4.0f)) {
                        removeIdx = static_cast<int>(i);
                    } else if (mp.x >= rdMin.x - Sx(3.0f) && mp.x < delMin.x - Sx(3.0f) &&
                               mp.y >= rdMin.y - Sx(4.0f) && mp.y <= rdMax.y + Sx(4.0f)) {
                        app.libRowIdx = static_cast<int>(i);
                        toggleBmReader(i);
                    } else if (mp.x >= uaMin.x - Sx(3.0f) && mp.x < rdMin.x - Sx(3.0f) &&
                               mp.y >= uaMin.y - Sx(4.0f) && mp.y <= uaMax.y + Sx(4.0f)) {
                        app.libRowIdx = static_cast<int>(i);
                        cycleBmUa(i);
                    } else if (mp.x >= jsMin.x - Sx(3.0f) && mp.x < uaMin.x - Sx(3.0f) &&
                               mp.y >= jsMin.y - Sx(4.0f) && mp.y <= jsMax.y + Sx(4.0f)) {
                        app.libRowIdx = static_cast<int>(i);
                        toggleBmJs(i);
                    } else {
                        app.libRowIdx = static_cast<int>(i);
                        app.navigate(app.bookmarks[i].url, app.bookmarks[i].uaMode, app.bookmarks[i].autoReader);
                        app.mode = DeckMode::Keyboard;
                        app.typeToPage = true;
                    }
                }
                ImGui::PopID();
            }
            if (app.menuActivate && !app.bookmarks.empty()) {
                app.menuActivate = false;
                const auto& bm = app.bookmarks[app.libRowIdx];
                app.navigate(bm.url, bm.uaMode, bm.autoReader);
                app.mode = DeckMode::Keyboard;
                app.typeToPage = true;
            }
            if (removeIdx >= 0) {
                app.bookmarks.erase(app.bookmarks.begin() + removeIdx);
                app.saveBookmarks();
            }
        }
    } else if (app.libSub == LibrarySubTab::History) {
        if (app.history.empty()) {
            ImGui::Dummy(ImVec2(0, Sx(12.0f)));
            ImGui::TextDisabled("%s", str.noHistory);
        } else {
            const float fullW = ImGui::GetContentRegionAvail().x;
            const float rowH = Sx(46.0f);
            for (size_t i = 0; i < app.history.size(); ++i) {
                ImGui::PushID(2000 + static_cast<int>(i));
                bool sel = (static_cast<int>(i) == app.libRowIdx);
                if (sel && scrollSel) ImGui::SetScrollHereY(0.5f);
                ImVec2 pos = ImGui::GetCursorScreenPos();
                if (DrawGlassButton(app, "##hist_row", ImVec2(fullW, rowH), sel ? BtnStyle::Primary : BtnStyle::SpecialKey)) {
                    app.libRowIdx = static_cast<int>(i);
                    app.navigate(app.history[i].url);
                    app.mode = DeckMode::Keyboard;
                    app.typeToPage = true;
                }
                ImDrawList* dl = ImGui::GetWindowDrawList();
                DrawFaviconAt(app, dl, app.history[i].url,
                              ImVec2(pos.x + Sx(12.0f), pos.y + (rowH - Sx(22.0f)) * 0.5f), Sx(22.0f));
                ImU32 tCol = ImGui::ColorConvertFloat4ToU32(sel ? acc.textOnAccent : pal.ink);
                ImU32 dCol = ImGui::ColorConvertFloat4ToU32(sel ? acc.textOnAccent : pal.muted);
                dl->AddText(ImVec2(pos.x + Sx(42.0f), pos.y + Sx(6.0f)), tCol,
                            TruncateUtf8(app.history[i].title, 44).c_str());
                dl->AddText(ImVec2(pos.x + Sx(42.0f), pos.y + Sx(24.0f)), dCol,
                            TruncateUtf8(app.history[i].url, 52).c_str());
                ImGui::PopID();
            }
            if (app.menuActivate && !app.history.empty()) {
                app.menuActivate = false;
                app.navigate(app.history[app.libRowIdx].url);
                app.mode = DeckMode::Keyboard;
                app.typeToPage = true;
            }
        }
    } else {
        if (app.downloads.empty()) {
            ImGui::Dummy(ImVec2(0, Sx(12.0f)));
            ImGui::TextDisabled("%s", str.noDownloads);
        } else {
            for (size_t i = 0; i < app.downloads.size(); ++i) {
                const auto& d = app.downloads[i];
                bool sel = (static_cast<int>(i) == app.libRowIdx);
                char rval[32];
                if (d->failed) std::snprintf(rval, sizeof(rval), "%s", Tr(app.lang, "ERRO", "ERR", "ERROR", "ОШИБКА", "ERR", "FEHLER"));
                else if (d->finished) std::snprintf(rval, sizeof(rval), "OK (100%%)");
                else std::snprintf(rval, sizeof(rval), "%d%%", static_cast<int>(d->progress * 100.0));
                ImGui::PushID(3000 + static_cast<int>(i));
                DrawBananaOptionRow(app, static_cast<int>(i), app.libRowIdx, "##dl_row",
                                    TruncateUtf8(d->filename, 36).c_str(), rval, false, sel && scrollSel);
                ImGui::PopID();
            }
        }
        app.menuActivate = false;
    }
    ImGui::EndChild();

    if (app.menuBack) {
        app.menuBack = false;
        app.mode = DeckMode::Keyboard;
    }
    const float libRowMaxX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    if (DrawBananaHintChip(app, "##lib_back", "B", Tr(app.lang, "Voltar", "Back", "Atrás", "Назад", "Retour", "Zurück"), footerH)) {
        app.mode = DeckMode::Keyboard;
    }
    if (!tab->url.empty()) {
        bool already = false;
        for (const auto& b : app.bookmarks) if (b.url == tab->url) { already = true; break; }
        if (!already) {
            ImGui::SameLine(0.0f, Sx(6.0f));
            if (DrawBananaHintChip(app, "##lib_addbm", "★", Tr(app.lang, "Salvar", "Save", "Guardar", "В закл.", "Enreg.", "Speich."), footerH)) {
                app.bookmarks.push_back({tab->title.empty() ? ExtractDomain(tab->url) : tab->title, tab->url, BookmarkUaMode::Default, false});
                app.saveBookmarks();
            }
        }
    }
    if (app.libSub == LibrarySubTab::Bookmarks && !app.bookmarks.empty() && app.libRowIdx < static_cast<int>(app.bookmarks.size())) {
        ImGui::SameLine(0.0f, Sx(6.0f));
        BookmarkUaMode curUa = app.bookmarks[app.libRowIdx].uaMode;
        const char* uaName = (curUa == BookmarkUaMode::Mobile) ? "MOB"
                           : ((curUa == BookmarkUaMode::Desktop) ? "PC" : "AUTO");
        if (DrawBananaHintChip(app, "##lib_uamode", "X", uaName, footerH, curUa != BookmarkUaMode::Default)) {
            int next = (static_cast<int>(curUa) + 1) % 3;
            app.bookmarks[app.libRowIdx].uaMode = static_cast<BookmarkUaMode>(next);
            app.saveBookmarks();
        }
        ImGui::SameLine(0.0f, Sx(6.0f));
        bool curRd = app.bookmarks[app.libRowIdx].autoReader;
        if (DrawBananaHintChip(app, "##lib_autoreader", "Y",
                               Tr(app.lang, "Leitura", "Reader", "Lectura", "Чтение", "Lecture", "Lesen"),
                               footerH, curRd)) {
            app.bookmarks[app.libRowIdx].autoReader = !curRd;
            app.saveBookmarks();
        }
    }
    if (itemCount > 0 && app.libSub != LibrarySubTab::Downloads) {
        float openW = Sx(122.0f);
        ImGui::SameLine(std::max(ImGui::GetCursorPosX() + Sx(6.0f), libRowMaxX - openW));
        if (DrawBananaHintChip(app, "##lib_open", "A", Tr(app.lang, "Abrir", "Open", "Abrir", "Открыть", "Ouvrir", "Öffnen"), footerH, true)) {
            if (app.libSub == LibrarySubTab::Bookmarks && app.libRowIdx < static_cast<int>(app.bookmarks.size())) {
                const auto& bm = app.bookmarks[app.libRowIdx];
                app.navigate(bm.url, bm.uaMode, bm.autoReader);
                app.mode = DeckMode::Keyboard;
                app.typeToPage = true;
            } else if (app.libSub == LibrarySubTab::History && app.libRowIdx < static_cast<int>(app.history.size())) {
                app.navigate(app.history[app.libRowIdx].url);
                app.mode = DeckMode::Keyboard;
                app.typeToPage = true;
            }
        }
    }
}

void DrawSettings(AppState& app) {
    const auto& str = S(app.lang);
    const Lang L = app.lang;
    const char* onTxt  = Tr(L, "Ligado", "On", "Activado", "Вкл", "Activé", "Ein");
    const char* offTxt = Tr(L, "Desligado", "Off", "Desactivado", "Выкл", "Désactivé", "Aus");
    const char* backTxt = Tr(L, "Voltar", "Back", "Atrás", "Назад", "Retour", "Zurück");
    const float footerH = Sx(36.0f);

    if (app.menuBack) {
        app.menuBack = false;
        if (app.settingsInCategory) {
            app.settingsInCategory = false;
        } else {
            app.mode = DeckMode::Keyboard;
            return;
        }
    }

    // Level 1: BananaOS 0.8 Grid of Category Cards with Icons
    if (!app.settingsInCategory) {
        constexpr int kCatTotal = 8;
        bool scrollSel = false;
        if (app.menuNavDelta != 0) {
            // Up/Down moves by 2-column row
            app.settingsCatIdx = (app.settingsCatIdx + app.menuNavDelta * 2 + kCatTotal) % kCatTotal;
            app.menuNavDelta = 0;
            scrollSel = true;
        }
        if (app.menuValDelta != 0) {
            app.settingsCatIdx = (app.settingsCatIdx + app.menuValDelta + kCatTotal) % kCatTotal;
            app.menuValDelta = 0;
            scrollSel = true;
        }
        app.settingsCatIdx = std::clamp(app.settingsCatIdx, 0, kCatTotal - 1);

        // Header pill ("Configurações" | "Escolha um grupo") — 3DS Home Menu style
        {
            const BananaPalette pal = GetEffectivePalette(app);
            const float hw = ImGui::GetContentRegionAvail().x;
            const float hh = Sx(42.0f);
            ImVec2 hMin = ImGui::GetCursorScreenPos();
            ImVec2 hMax(hMin.x + hw, hMin.y + hh);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            DrawBananaBox(dl, hMin, hMax, hh * 0.5f, pal.panelBand, pal.panelBody, pal.panelLow, pal.edge, pal.shadow, 1.4f);
            ImFont* fB = app.fontBold ? app.fontBold : ImGui::GetFont();
            ImFont* fR = app.fontRegular ? app.fontRegular : ImGui::GetFont();
            const char* hLeft = Tr(L, "Configurações", "Settings", "Ajustes", "Настройки", "Paramètres", "Einstellungen");
            const char* hRight = Tr(L, "Escolha um grupo", "Choose a group", "Elige un grupo", "Выберите раздел", "Choisir un groupe", "Gruppe wählen");
            ImVec2 lSz = fB->CalcTextSizeA(Sx(19.0f), FLT_MAX, 0.0f, hLeft);
            ImVec2 rSz = fR->CalcTextSizeA(Sx(14.5f), FLT_MAX, 0.0f, hRight);
            dl->AddText(fB, Sx(19.0f), ImVec2(hMin.x + Sx(20.0f), hMin.y + (hh - lSz.y) * 0.5f), ImGui::ColorConvertFloat4ToU32(pal.ink), hLeft);
            dl->AddText(fR, Sx(14.5f), ImVec2(hMax.x - rSz.x - Sx(20.0f), hMin.y + (hh - rSz.y) * 0.5f), ImGui::ColorConvertFloat4ToU32(pal.muted), hRight);
            ImGui::Dummy(ImVec2(hw, hh));
        }
        ImGui::Dummy(ImVec2(0, Sx(6.0f)));

        const char* catNames[kCatTotal] = {
            str.secBrowsing,
            str.secAppearance,
            str.secGeneral,
            str.secPrivacy,
            str.secControls,
            "Debug",
            str.secAbout,
            str.exitBrowserBtn
        };
        const char* catSubs[kCatTotal] = {
            Tr(L, "Modo, YouTube, Buscador", "Mode, YouTube, Search", "Modo, YouTube, Buscador", "Режим, YouTube, Поиск", "Mode, YouTube, Moteur", "Modus, YouTube, Suche"),
            Tr(L, "Tema, Cor, Adaptativa", "Theme, Color, Adaptive", "Tema, Color, Adaptativo", "Тема, Цвет, Адаптация", "Thème, Couleur", "Design, Farbe"),
            Tr(L, "Idioma, Perfil, Tela", "Language, Profile, Screen", "Idioma, Perfil, Pantalla", "Язык, Профиль, Экран", "Langue, Profil, Écran", "Sprache, Profil"),
            Tr(L, "AdBlock, Limpar dados", "AdBlock, Clear data", "AdBlock, Borrar datos", "AdBlock, Очистка", "AdBlock, Données", "AdBlock, Daten"),
            Tr(L, "Botões e Analógicos", "Buttons & Sticks", "Botones y Sticks", "Кнопки и стики", "Boutons et Sticks", "Tasten & Sticks"),
            Tr(L, "User-Agent, RAM, Perfil", "User-Agent, RAM, Profile", "User-Agent, RAM, Perfil", "User-Agent, ОЗУ, Профиль", "User-Agent, RAM, Profil", "User-Agent, RAM, Profil"),
            kAppVersion,
            Tr(L, "Fechar navegador", "Close browser", "Cerrar navegador", "Закрыть браузер", "Fermer", "Beenden")
        };
        const char* catDescs[kCatTotal] = {
            Tr(L, "Escolha entre Mobile e Desktop, qualidade máxima do YouTube, buscador padrão, zoom e modo leve.",
                  "Choose Mobile or Desktop mode, YouTube max quality, default search engine, zoom and lite mode.",
                  "Elige modo Móvil o Escritorio, calidad de YouTube, buscador, zoom y modo ligero.",
                  "Выбор режима Mobile/Desktop, качества YouTube, поисковика, масштаба и лёгкого режима.",
                  "Mode Mobile ou Bureau, qualité YouTube, moteur de recherche, zoom et mode léger.",
                  "Wähle Mobile/Desktop, YouTube-Qualität, Suchmaschine, Zoom und Lite-Modus."),
            Tr(L, "Personalize o tema Escuro ou Claro, cor de destaque e a cor adaptativa que combina com cada site.",
                  "Customize Dark or Light theme, accent color, and adaptive site color matching each webpage.",
                  "Personaliza tema Oscuro o Claro, color de acento y color adaptativo según cada sitio.",
                  "Настройте тёмную или светлую тему, акцентный цвет и адаптацию под цвета сайтов.",
                  "Personnalisez le thème sombre ou clair, la couleur d'accent et la couleur adaptative.",
                  "Passe Dunkel-/Hell-Design, Akzentfarbe und adaptive Webseitenfarben an."),
            Tr(L, "Altere seu nome de perfil, idioma do navegador, tempo para apagar a tela e monitor de desempenho.",
                  "Change your profile name, browser language, bottom screen sleep timer and performance monitor.",
                  "Cambia tu nombre, idioma, tiempo para apagar la pantalla inferior y monitor de rendimiento.",
                  "Измените имя профиля, язык, таймер отключения нижнего экрана и монитор ресурсов.",
                  "Modifiez votre nom, langue, extinction de l'écran inférieur et moniteur système.",
                  "Ändere Profilname, Sprache, Bildschirm-Timer und Leistungsmonitor."),
            Tr(L, "Ative ou desative o bloqueador nativo de anúncios e limpe cookies, histórico e cache em disco.",
                  "Enable or disable the native ad blocker and clear cookies, history and disk cache.",
                  "Activa o desactiva el bloqueador nativo y limpia cookies, historial y caché.",
                  "Включите или отключите блокировщик рекламы и очистите cookie, историю и кэш.",
                  "Activez ou désactivez le bloqueur de pubs et effacez cookies, historique et cache.",
                  "Aktiviere den Werbeblocker und lösche Cookies, Verlauf sowie Cache."),
            Tr(L, "Consulte todos os atalhos de botões, gatilhos, D-Pad e analógicos no RG DS e RG DS+.",
                  "View all button, trigger, D-Pad and analog stick shortcuts on RG DS and RG DS+.",
                  "Consulta todos los atajos de botones, gatillos, cruceta y sticks.",
                  "Просмотрите все горячие кнопки, триггеры, крестовину и стики.",
                  "Consultez tous les raccourcis des boutons, gâchettes et sticks.",
                  "Sieh dir alle Tasten-, Trigger-, Steuerkreuz- und Stick-Kürzel an."),
            Tr(L, "Troque o User-Agent (Linux, Safari, TV), simule o perfil de 1 GB e monitore o uso de RAM.",
                  "Switch User-Agent (Linux, Safari, TV), simulate the 1 GB profile and inspect RAM usage.",
                  "Cambia el User-Agent (Linux, Safari, TV), simula el perfil de 1 GB y revisa la RAM.",
                  "Смена User-Agent (Linux, Safari, TV), тест профиля 1 ГБ и мониторинг ОЗУ.",
                  "Changez le User-Agent (Linux, Safari, TV), simulez le profil 1 Go et suivez la RAM.",
                  "Wechsle User-Agent (Linux, Safari, TV), simuliere das 1-GB-Profil und prüfe den RAM."),
            Tr(L, "Informações sobre a versão do BananaBrowser, motor WPEWebKit, GPU Panfrost e memória RAM.",
                  "Details about BananaBrowser version, WPEWebKit engine, Panfrost GPU and system RAM.",
                  "Información sobre BananaBrowser, motor WPEWebKit, GPU Panfrost y RAM.",
                  "Сведения о версии BananaBrowser, движке WPEWebKit, GPU Panfrost и ОЗУ.",
                  "Informations sur BananaBrowser, moteur WPEWebKit, GPU Panfrost et RAM.",
                  "Infos zu BananaBrowser, WPEWebKit-Engine, Panfrost-GPU und RAM."),
            Tr(L, "Salva suas abas e configurações atuais e encerra o BananaBrowser com segurança.",
                  "Saves your open tabs and settings and safely exits BananaBrowser.",
                  "Guarda tus pestañas y ajustes actuales y cierra BananaBrowser.",
                  "Сохраняет открытые вкладки и настройки и безопасно закрывает браузер.",
                  "Enregistre vos onglets et paramètres puis quitte BananaBrowser.",
                  "Speichert Tabs sowie Einstellungen und beendet BananaBrowser sicher.")
        };
        const int catCounts[kCatTotal] = {10, 3, 4, 2, 13, 8, 5, 0};

        // Update Top Screen summary card for currently focused category
        app.settingsTopBread = Tr(L, "CONFIGURAÇÕES", "SETTINGS", "AJUSTES", "НАСТРОЙКИ", "PARAMÈTRES", "EINSTELLUNGEN");
        app.settingsTopTitle = catNames[app.settingsCatIdx];
        if (catCounts[app.settingsCatIdx] > 0) {
            char subBuf[48];
            std::snprintf(subBuf, sizeof(subBuf), "%d %s", catCounts[app.settingsCatIdx],
                          Tr(L, "configurações", "settings", "ajustes", "параметров", "paramètres", "Optionen"));
            app.settingsTopSub = subBuf;
        } else {
            app.settingsTopSub = catSubs[app.settingsCatIdx];
        }
        app.settingsTopDesc = catDescs[app.settingsCatIdx];
        app.settingsTopIconKind = app.settingsCatIdx;

        const float listH = std::max(Sx(120.0f), ImGui::GetContentRegionAvail().y - footerH - Sx(6.0f));
        ImGui::BeginChild("SettingsCats", ImVec2(0, listH), false);
        HandleTouchDragScroll(app, true, false);

        const BananaPalette pal = GetEffectivePalette(app);
        const ActiveAccent acc = GetActiveAccent(app);
        const bool dark = app.isDarkUi();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImFont* fB = app.fontBold ? app.fontBold : ImGui::GetFont();
        ImFont* fR = app.fontRegular ? app.fontRegular : ImGui::GetFont();

        const float fullW = ImGui::GetContentRegionAvail().x;
        const float gapX = Sx(10.0f);
        const float gapY = Sx(9.0f);
        const float cardW = std::floor((fullW - gapX) * 0.5f);
        const float cardH = Sx(116.0f);

        int enterCat = -1;
        for (int i = 0; i < kCatTotal; ++i) {
            if (i % 2 == 1) ImGui::SameLine(0.0f, gapX);
            else if (i > 0) ImGui::Dummy(ImVec2(0, gapY - ImGui::GetStyle().ItemSpacing.y));

            ImGui::PushID(500 + i);
            bool sel = (i == app.settingsCatIdx);
            if (sel && scrollSel) ImGui::SetScrollHereY(0.5f);

            ImVec2 pos = ImGui::GetCursorScreenPos();
            ImVec2 pMax(pos.x + cardW, pos.y + cardH);
            bool clicked = ImGui::InvisibleButton("##cat_card", ImVec2(cardW, cardH));
            bool held = ImGui::IsItemActive();
            if (clicked) {
                app.settingsCatIdx = i;
                enterCat = i;
            }

            ImVec4 body = sel ? acc.color : pal.panelBody;
            ImVec4 band = sel ? MixColor(acc.color, ImVec4(1, 1, 1, 1), 0.20f) : pal.panelBand;
            ImVec4 low  = sel ? MixColor(acc.color, ImVec4(0, 0, 0, 1), 0.28f) : pal.panelLow;
            if (held) std::swap(band, low);
            DrawBananaBox(dl, pos, pMax, Sx(15.0f), band, body, low, pal.edge, pal.shadow, sel ? 1.6f : 1.3f);

            ImU32 icCol = sel ? ImGui::ColorConvertFloat4ToU32(acc.textOnAccent) : GetSettingsCategoryColor(i, dark);
            float cx = pos.x + cardW * 0.5f;
            DrawSettingsCategoryIcon(dl, ImVec2(cx, pos.y + Sx(30.0f)), Sx(38.0f), i, icCol);

            ImU32 tCol = ImGui::ColorConvertFloat4ToU32(sel ? acc.textOnAccent : pal.ink);
            ImU32 sCol = ImGui::ColorConvertFloat4ToU32(sel ? acc.textOnAccent : pal.muted);
            dl->PushClipRect(ImVec2(pos.x + Sx(8.0f), pos.y + Sx(4.0f)), ImVec2(pMax.x - Sx(8.0f), pMax.y - Sx(4.0f)), true);
            ImVec2 tSz = fB->CalcTextSizeA(Sx(20.0f), FLT_MAX, 0.0f, catNames[i]);
            ImVec2 sSz = fR->CalcTextSizeA(Sx(15.5f), FLT_MAX, 0.0f, catSubs[i]);
            dl->AddText(fB, Sx(20.0f), ImVec2(cx - std::min(tSz.x, cardW - Sx(16.0f)) * 0.5f, pos.y + Sx(58.0f)), tCol, catNames[i]);
            dl->AddText(fR, Sx(15.5f), ImVec2(cx - std::min(sSz.x, cardW - Sx(16.0f)) * 0.5f, pos.y + Sx(84.0f)), sCol, catSubs[i]);
            dl->PopClipRect();
            ImGui::PopID();
        }
        if (app.menuActivate) {
            app.menuActivate = false;
            enterCat = app.settingsCatIdx;
        }
        ImGui::EndChild();

        const float rootMaxX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        if (DrawBananaHintChip(app, "##st_back_root", "B", Tr(L, "Fechar", "Close", "Cerrar", "Закрыть", "Fermer", "Schließen"), footerH)) {
            app.mode = DeckMode::Keyboard;
        }
        float openW = Sx(122.0f);
        ImGui::SameLine(std::max(ImGui::GetCursorPosX() + Sx(8.0f), rootMaxX - openW));
        if (DrawBananaHintChip(app, "##st_open_cat", "A", Tr(L, "Abrir", "Open", "Abrir", "Открыть", "Ouvrir", "Öffnen"), footerH, true)) {
            enterCat = app.settingsCatIdx;
        }

        if (enterCat >= 0) {
            if (enterCat == 7) {
                app.running = false;
            } else {
                static const SettingsSection kSecMap[7] = {
                    SettingsSection::Browsing,
                    SettingsSection::Appearance,
                    SettingsSection::General,
                    SettingsSection::Privacy,
                    SettingsSection::Controls,
                    SettingsSection::Debug,
                    SettingsSection::About
                };
                app.settingsSec = kSecMap[enterCat];
                app.settingsInCategory = true;
                app.settingsRowIdx = 0;
                app.markBottomDirty(3);
            }
        }
        return;
    }

    // Level 2: Inside a BananaOS Settings Category ("Display & sound  01 / 11" -> Toggle switch or ◀ value ▶)
    struct MenuRowSpec {
        std::string label;
        std::string val;
        bool arrows = true;
        std::function<void(int dir)> onStep;
        std::string desc;
    };
    std::vector<MenuRowSpec> rows;
    const char* secTitle = str.secGeneral;

    if (app.settingsSec == SettingsSection::Browsing) {
        secTitle = str.secBrowsing;
        rows.push_back({str.startPageTitle, app.useStartPage ? onTxt : offTxt, true, [&](int) {
            app.useStartPage = !app.useStartPage;
            app.saveSettings();
        }, Tr(L, "Mostra uma tela inicial rápida com busca e seus favoritos em grade ao abrir uma nova aba.",
                 "Shows a fast start page with search and bookmark cards whenever you open a new tab.",
                 "Muestra una página de inicio rápida con búsqueda y favoritos al abrir una pestaña.",
                 "Показывает быструю стартовую страницу с поиском и закладками в новой вкладке.",
                 "Affiche une page d'accueil rapide avec recherche et favoris dans un nouvel onglet.",
                 "Zeigt beim Öffnen eines neuen Tabs eine Startseite mit Suche und Lesezeichen.")});
        rows.push_back({str.modeLbl, app.mobileMode ? str.modeMobile : str.modeDesktop, true, [&](int) {
            app.mobileMode = !app.mobileMode;
            WebTab* cur = app.tabs.empty() ? nullptr : app.currentTab();
            if (cur) cur->uaOverride = BookmarkUaMode::Default;
            app.applySettingsToAllTabs(false);
            if (cur && cur->webView && !cur->is_hibernated && !cur->url.empty()) {
                std::string rewritten = AppState::RewriteUrlForMode(cur->url, app.isTabMobile(cur));
                if (rewritten != cur->url) {
                    cur->url = rewritten;
                    webkit_web_view_load_uri(cur->webView, rewritten.c_str());
                } else {
                    webkit_web_view_reload(cur->webView);
                }
            }
            app.saveSettings();
        }, Tr(L, "Alterna entre a versão Mobile (leve e adaptada para tela pequena) e Desktop (layout completo de PC).",
                 "Switches between Mobile mode (lighter, small-screen layout) and Desktop mode (full PC layout).",
                 "Alterna entre versión Móvil (ligera) y Escritorio (diseño completo de PC).",
                 "Переключает режим Mobile (лёгкий для малого экрана) и Desktop (полная версия ПК).",
                 "Bascule entre le mode Mobile (léger) et le mode Bureau (affichage PC complet).",
                 "Wechselt zwischen Mobil-Modus (leicht) und Desktop-Modus (vollständige PC-Ansicht).")});
        const char* yqVal = (app.videoQuality == VideoQuality::Cap360p) ? str.ytQual360
                          : ((app.videoQuality == VideoQuality::Cap480p) ? str.ytQual480 : str.ytQualAuto);
        rows.push_back({str.ytQualLbl, yqVal, true, [&](int dir) {
            static const VideoQuality kOrd[3] = {VideoQuality::Cap360p, VideoQuality::Cap480p, VideoQuality::Auto};
            int cur = (app.videoQuality == VideoQuality::Cap360p) ? 0 : ((app.videoQuality == VideoQuality::Cap480p) ? 1 : 2);
            cur = (cur + dir + 3) % 3;
            app.videoQuality = kOrd[cur];
            app.applyAdBlockState();
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView) webkit_web_view_reload(app.currentTab()->webView);
        }, Tr(L, "Limita a resolução máxima no YouTube (360p economiza mais CPU/RAM, 480p é o nativo da tela, Auto segue a rede).",
                 "Caps maximum YouTube resolution (360p saves CPU/RAM, 480p matches screen height, Auto adapts to network).",
                 "Limita la resolución máxima en YouTube (360p ahorra CPU/RAM, 480p es nativo, Auto adapta).",
                 "Ограничивает разрешение YouTube (360p экономит ЦП/ОЗУ, 480p — нативно, Auto — по сети).",
                 "Limite la résolution YouTube (360p économe, 480p natif, Auto selon le réseau).",
                 "Begrenzt die YouTube-Auflösung (360p spart CPU/RAM, 480p nativ, Auto nach Netz).")});
        rows.push_back({"JavaScript", app.jsEnabled ? onTxt : offTxt, true, [&](int) {
            app.jsEnabled = !app.jsEnabled;
            app.applySettingsToAllTabs(false);
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView && !app.currentTab()->url.empty()) {
                webkit_web_view_reload(app.currentTab()->webView);
            }
        }, Tr(L, "Habilita ou desabilita o JavaScript globalmente (você também pode desabilitar por favorito na Biblioteca).",
                 "Enables or disables JavaScript globally (you can also disable it per bookmark in Library).",
                 "Habilita o deshabilita JavaScript globalmente (también configurable por favorito).",
                 "Включает или отключает JavaScript глобально (также настраивается для каждой закладки).",
                 "Active ou désactive JavaScript globalement (aussi réglable par favori).",
                 "Aktiviert oder deaktiviert JavaScript global (auch pro Lesezeichen einstellbar).")});
        rows.push_back({str.liteModeTitle, app.liteMode ? onTxt : offTxt, true, [&](int) {
            app.liteMode = !app.liteMode;
            app.applyAdBlockState();
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView && !app.currentTab()->url.empty()) {
                webkit_web_view_reload(app.currentTab()->webView);
            }
        }, Tr(L, "Remove efeitos pesados de desfoque (blur) e sombras das páginas para deixar a rolagem mais fluida.",
                 "Strips heavy CSS blur and shadow effects from webpages for smoother scrolling and lower GPU load.",
                 "Elimina desenfoques (blur) y sombras pesadas de las páginas para un desplazamiento fluido.",
                 "Отключает тяжёлые эффекты размытия и теней на сайтах для более плавной прокрутки.",
                 "Supprime les flous et ombres CSS lourds pour un défilement plus fluide.",
                 "Entfernt schwere CSS-Unschärfen und Schatten für flüssigeres Scrollen.")});
        rows.push_back({str.imgOptTitle, app.limitImages ? onTxt : offTxt, true, [&](int) {
            app.limitImages = !app.limitImages;
            app.applyAdBlockState();
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView && !app.currentTab()->url.empty()) {
                webkit_web_view_reload(app.currentTab()->webView);
            }
        }, Tr(L, "Reduz imagens 4K e miniaturas muito grandes para economizar memória RAM sem perder nitidez na tela.",
                 "Downscales oversized 4K images and large thumbnails to save RAM while keeping them sharp on screen.",
                 "Reduce imágenes 4K y miniaturas grandes para ahorrar memoria RAM.",
                 "Уменьшает слишком крупные изображения 4K для экономии оперативной памяти.",
                 "Réduit les images 4K surdimensionnées pour économiser la mémoire vive.",
                 "Skaliert übergroße 4K-Bilder herunter, um Arbeitsspeicher zu sparen.")});
        rows.push_back({Tr(L, "Navegação por D-Pad (Links)", "D-Pad Link Navigation", "Navegación con D-Pad (Enlaces)", "Навигация D-Pad по ссылкам", "Navigation D-Pad (Liens)", "D-Pad-Linknavigation"), app.spatialNav ? onTxt : offTxt, true, [&](int) {
            app.spatialNav = !app.spatialNav;
            app.applySettingsToAllTabs(false);
            app.saveSettings();
        }, Tr(L, "Permite pular entre links e botões da página usando o D-Pad quando não estiver no modo cursor.",
                 "Lets you jump between links and buttons on the page using the D-Pad instead of scrolling.",
                 "Permite saltar entre enlaces y botones de la página usando la cruceta.",
                 "Позволяет перемещаться между ссылками и кнопками на странице с помощью D-Pad.",
                 "Permet de naviguer entre les liens et boutons de la page avec la croix directionnelle.",
                 "Ermöglicht das Springen zwischen Links und Schaltflächen per Steuerkreuz.")});
        rows.push_back({Tr(L, "Limitar a 30 FPS", "Cap at 30 FPS", "Limitar a 30 FPS", "Лимит 30 FPS", "Limiter à 30 FPS", "Auf 30 FPS begrenzen"), app.cap30Fps ? onTxt : offTxt, true, [&](int) {
            app.cap30Fps = !app.cap30Fps;
            app.saveSettings();
        }, Tr(L, "Limita a taxa de quadros da interface para 30 FPS, reduzindo consumo de bateria e aquecimento.",
                 "Caps UI rendering at 30 FPS to reduce battery drain and heat during long sessions.",
                 "Limita la interfaz a 30 FPS para ahorrar batería y reducir el calor.",
                 "Ограничивает частоту кадров интерфейса до 30 FPS для экономии заряда батареи.",
                 "Limite l'interface à 30 FPS pour réduire la consommation de batterie.",
                 "Begrenzt die UI auf 30 FPS, um Akku zu sparen und Wärme zu reduzieren.")});
        rows.push_back({str.aspectLbl, VideoAspectLabel(app.videoAspect, app.lang), true, [&](int dir) {
            int cur = static_cast<int>(app.videoAspect);
            app.videoAspect = static_cast<VideoAspect>((cur + dir + 4) % 4);
            app.saveSettings();
            app.applyVideoAspectToAllTabs();
        }, Tr(L, "Define como vídeos em tela cheia preenchem a tela superior (Ajustar, Esticar, Preencher ou Zoom).",
                 "Controls how fullscreen videos fit the top screen (Fit, Stretch, Fill or Zoom).",
                 "Define cómo se ajustan los videos en pantalla completa (Ajustar, Estirar, Rellenar o Zoom).",
                 "Определяет заполнение верхнего экрана в полном экране (Вписать, Растянуть, Заполнить, Зум).",
                 "Définit le cadrage des vidéos en plein écran (Ajuster, Étirer, Remplir ou Zoom).",
                 "Legt fest, wie Vollbildvideos auf den oberen Bildschirm passen.")});
        const char* engNames[4] = {"DuckDuckGo Lite", "DuckDuckGo", "Google", "Brave"};
        rows.push_back({str.searchLbl, engNames[static_cast<int>(app.searchEngine)], true, [&](int dir) {
            int cur = static_cast<int>(app.searchEngine);
            app.searchEngine = static_cast<SearchEngine>((cur + dir + 4) % 4);
            app.saveSettings();
        }, Tr(L, "Escolhe o mecanismo de busca usado quando você pesquisa pela barra de endereço ou página inicial.",
                 "Selects the default search engine used from the address bar and start page.",
                 "Elige el buscador predeterminado para la barra de direcciones y página de inicio.",
                 "Выбирает поисковую систему для адресной строки и стартовой страницы.",
                 "Choisit le moteur de recherche utilisé depuis la barre d'adresse et l'accueil.",
                 "Wählt die Standardsuchmaschine für Adressleiste und Startseite.")});
        char zlbl[16];
        std::snprintf(zlbl, sizeof(zlbl), "%d%%", app.defaultZoomPct);
        rows.push_back({str.defaultZoomLbl, zlbl, true, [&](int dir) {
            static const int kZ[4] = {70, 80, 90, 100};
            int cur = 1;
            for (int i = 0; i < 4; ++i) if (app.defaultZoomPct == kZ[i]) cur = i;
            cur = (cur + dir + 4) % 4;
            app.queueZoomChange(kZ[cur], true);
        }, Tr(L, "Define o nível de zoom padrão aplicado ao abrir qualquer site.",
                 "Sets the default page zoom percentage applied when opening websites.",
                 "Define el nivel de zoom predeterminado al abrir cualquier sitio web.",
                 "Задаёт масштаб страниц по умолчанию при открытии сайтов.",
                 "Définit le niveau de zoom par défaut appliqué aux sites web.",
                 "Legt die Standard-Zoomstufe für Webseiten fest.")});
    } else if (app.settingsSec == SettingsSection::Appearance) {
        secTitle = str.secAppearance;
        const char* thName = (app.theme == ThemeMode::Light) ? str.themeLight : str.themeDark;
        rows.push_back({str.themeLbl, thName, true, [&](int) {
            app.theme = (app.theme == ThemeMode::Light) ? ThemeMode::Dark : ThemeMode::Light;
            app.themeDirty = true;
            app.saveSettings();
        }, Tr(L, "Alterna a interface do navegador entre o tema Claro (estilo 3DS) e o tema Escuro.",
                 "Switches the browser interface between Light (3DS style) and Dark themes.",
                 "Alterna la interfaz del navegador entre el tema Claro y el tema Oscuro.",
                 "Переключает интерфейс браузера между светлой и тёмной темой.",
                 "Bascule l'interface du navigateur entre le thème Clair et le thème Sombre.",
                 "Wechselt die Oberfläche zwischen hellem und dunklem Design.")});
        const char* acName = AccentLabel(app.accentIdx, L);
        rows.push_back({str.accentLbl, acName, true, [&](int dir) {
            app.accentIdx = (app.accentIdx + dir + kAccentCount) % kAccentCount;
            app.themeDirty = true;
            app.saveSettings();
        }, Tr(L, "Escolhe a cor principal usada em abas selecionadas, botões de destaque e controles ativos.",
                 "Picks the main accent color used for selected tabs, highlights and active controls.",
                 "Elige el color principal para pestañas activas, botones y selecciones.",
                 "Выбирает акцентный цвет для активных вкладок, кнопок и выделения.",
                 "Choisit la couleur d'accentuation des onglets actifs et boutons principaux.",
                 "Wählt die Akzentfarbe für aktive Tabs und hervorgehobene Schaltflächen.")});
        rows.push_back({Tr(L, "Cor adaptativa do site", "Adaptive site color", "Color adaptativo del sitio", "Адаптивный цвет сайта", "Couleur adaptative du site", "Adaptive Seitenfarbe"),
                        app.adaptiveSiteColor ? onTxt : offTxt, true, [&](int) {
            app.adaptiveSiteColor = !app.adaptiveSiteColor;
            app.markBottomDirty(3);
            app.saveSettings();
        }, Tr(L, "Adapta as cores da barra e teclado na tela inferior para combinar com a cor do site aberto.",
                 "Tints the bottom deck bars and keyboard to match the color palette of the current website.",
                 "Adapta los colores de la pantalla inferior al tema del sitio web actual.",
                 "Подстраивает цвета нижней панели под палитру открытого сайта.",
                 "Adapte les couleurs de l'écran inférieur à celles du site visité.",
                 "Passt die Farben des unteren Bildschirms an die aktuelle Webseite an.")});
    } else if (app.settingsSec == SettingsSection::General) {
        secTitle = str.secGeneral;
        std::string profVal = app.userName.empty() ? std::string(str.profileNoName) : app.userName;
        rows.push_back({str.profileTitle, profVal, false, [&](int) {
            app.userNameBackup = app.userName;
            app.editingProfileName = true;
            app.typeToPage = false;
            app.mode = DeckMode::Keyboard;
        }, Tr(L, "Define seu apelido exibido na saudação da tela inicial e no avatar do perfil.",
                 "Sets your nickname shown on the start page greeting and profile avatar.",
                 "Define tu nombre mostrado en la bienvenida de la página de inicio.",
                 "Задаёт ваше имя для приветствия на стартовой странице и аватара.",
                 "Définit votre pseudo affiché sur la page d'accueil et votre avatar.",
                 "Legt deinen Spitznamen für die Startseite und den Profil-Avatar fest.")});
        const char* langLabel = Tr(L, "Português (BR)", "English", "Español", "Русский", "Français", "Deutsch");
        rows.push_back({str.languageLbl, langLabel, true, [&](int dir) {
            int cur = static_cast<int>(app.lang);
            app.lang = static_cast<Lang>((cur + dir + 6) % 6);
            app.kbLayer = (app.lang == Lang::Ru) ? KbLayer::Cyrillic : KbLayer::Alpha;
            app.applySettingsToAllTabs(false);
            app.saveSettings();
        }, Tr(L, "Altera o idioma de todos os menus, mensagens e layout padrão do teclado virtual.",
                 "Changes the language for all menus, prompts and the default virtual keyboard layout.",
                 "Cambia el idioma de los menús y la distribución del teclado virtual.",
                 "Меняет язык всех меню и раскладку виртуальной клавиатуры по умолчанию.",
                 "Change la langue des menus et la disposition par défaut du clavier virtuel.",
                 "Ändert die Sprache aller Menüs sowie das Standard-Tastaturlayout.")});
        const char* offLbl = (app.bottomAutoOffSec == 15) ? "15s"
                           : ((app.bottomAutoOffSec == 30) ? "30s"
                           : ((app.bottomAutoOffSec == 60) ? "1 min" : str.autoOffNever));
        rows.push_back({str.autoOffLbl, offLbl, true, [&](int dir) {
            static const int kSec[4] = {0, 15, 30, 60};
            int cur = 0;
            for (int i = 0; i < 4; ++i) if (app.bottomAutoOffSec == kSec[i]) cur = i;
            cur = (cur + dir + 4) % 4;
            app.bottomAutoOffSec = kSec[cur];
            app.lastBottomTouchMs = SDL_GetTicks();
            app.saveSettings();
        }, Tr(L, "Apaga automaticamente a tela inferior após um tempo sem toques para economizar bateria ao ver vídeos.",
                 "Automatically turns off the bottom screen backlight after inactivity to save battery.",
                 "Apaga la pantalla inferior tras inactividad para ahorrar batería al ver videos.",
                 "Автоматически гасит нижний экран при бездействии для экономии батареи.",
                 "Éteint automatiquement l'écran inférieur après inactivité pour économiser la batterie.",
                 "Schaltet den unteren Bildschirm bei Inaktivität automatisch ab, um Akku zu sparen.")});
        rows.push_back({str.dtapWakeTitle, app.doubleTapWake ? onTxt : offTxt, true, [&](int) {
            app.doubleTapWake = !app.doubleTapWake;
            app.saveSettings();
        }, Tr(L, "Exige dois toques rápidos para reacender a tela inferior apagada, evitando toques acidentais.",
                 "Requires a quick double-tap to wake the dimmed bottom screen, preventing accidental touches.",
                 "Requiere doble toque para encender la pantalla inferior apagada.",
                 "Требует двойного касания для пробуждения нижнего экрана, защищая от случайных нажатий.",
                 "Exige un double appui pour réveiller l'écran inférieur afin d'éviter les faux contacts.",
                 "Erfordert Doppeltippen zum Aufwecken des unteren Bildschirms gegen Fehleingaben.")});
    } else if (app.settingsSec == SettingsSection::Privacy) {
        secTitle = str.secPrivacy;
        rows.push_back({str.adBlockTitle, app.adBlockEnabled ? onTxt : offTxt, true, [&](int) {
            app.adBlockEnabled = !app.adBlockEnabled;
            app.applyAdBlockState();
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView && !app.currentTab()->url.empty()) {
                webkit_web_view_reload(app.currentTab()->webView);
            }
        }, Tr(L, "Bloqueia anúncios, rastreadores e scripts de telemetria para carregar sites mais rápido e gastar menos RAM.",
                 "Blocks ads, trackers and telemetry scripts for faster page loads and lower RAM usage.",
                 "Bloquea anuncios, rastreadores y telemetría para cargar páginas más rápido.",
                 "Блокирует рекламу, трекеры и телеметрию для ускорения загрузки и экономии ОЗУ.",
                 "Bloque les publicités et traceurs pour charger plus vite et économiser la RAM.",
                 "Blockiert Werbung und Tracker für schnelleres Laden und weniger RAM-Verbrauch.")});
        const char* clrStatus = (SDL_GetTicks() < app.clearedToastUntil) ? str.clearedMsg : "▶";
        rows.push_back({str.clearDataBtn, clrStatus, false, [&](int) {
            if (app.dataManager) {
                webkit_website_data_manager_clear(
                    app.dataManager,
                    static_cast<WebKitWebsiteDataTypes>(WEBKIT_WEBSITE_DATA_ALL),
                    0, nullptr, nullptr, nullptr
                );
            }
            std::error_code ec;
            fs::remove_all(app.dataDir + "/webcache", ec);
            fs::remove_all(app.dataDir + "/webdata/serviceworkers", ec);
            fs::remove(app.dataDir + "/webcache.tar", ec);
            if (!app.liveDataDir.empty()) {
                fs::remove_all(app.liveDataDir + "/webdata/serviceworkers", ec);
                std::ofstream marker(app.liveDataDir + "/.cleared", std::ios::trunc);
                marker << "1\n";
            }
            app.clearedToastUntil = SDL_GetTicks() + 2500;
        }, Tr(L, "Apaga todos os cookies de login, cache de páginas, histórico e dados salvos de sites.",
                 "Erases all login cookies, page cache, browsing history and stored site data.",
                 "Elimina todas las cookies, caché, historial y datos guardados de sitios.",
                 "Удаляет все файлы cookie, кэш, историю и локальные данные сайтов.",
                 "Efface tous les cookies, le cache, l'historique et les données des sites.",
                 "Löscht alle Cookies, Cache, Verlauf und gespeicherte Webseitendaten.")});
    } else if (app.settingsSec == SettingsSection::Controls) {
        secTitle = str.secControls;
        const char* ctrlDesc = Tr(L, "Atalho físico do controle no RG DS / RG DS+ para navegar sem precisar tocar na tela.",
                                     "Hardware gamepad shortcut on RG DS / RG DS+ for hands-free browsing.",
                                     "Atajo físico del mando en RG DS / RG DS+.",
                                     "Аппаратная горячая кнопка геймпада на RG DS / RG DS+.",
                                     "Raccourci physique de la manette sur RG DS / RG DS+.",
                                     "Hardware-Gamepad-Kürzel auf RG DS / RG DS+.");
        rows.push_back({Tr(L, "Cursor (tela superior)", "Move virtual cursor", "Cursor virtual", "Виртуальный курсор", "Curseur virtuel", "Virtueller Cursor"),
                        Tr(L, "Analógico Esq.", "Left Stick", "Stick Izq.", "Левый стик", "Stick Gauche", "Linker Stick"), false, nullptr, ctrlDesc});
        rows.push_back({Tr(L, "Rolar página suavemente", "Smooth scroll page", "Desplazamiento suave", "Плавная прокрутка", "Défilement fluide", "Sanftes Scrollen"),
                        Tr(L, "Analógico Dir.", "Right Stick", "Stick Der.", "Правый стик", "Stick Droit", "Rechter Stick"), false, nullptr, ctrlDesc});
        rows.push_back({Tr(L, "Clicar no cursor", "Click at cursor", "Clic en cursor", "Клик курсором", "Clic au curseur", "Klick am Cursor"), "A / L3", false, nullptr, ctrlDesc});
        rows.push_back({Tr(L, "Play / Pausar vídeo", "Play / Pause video", "Reproducir / Pausar", "Плей / Пауза видео", "Lecture / Pause", "Play / Pause"), "Y", false, nullptr, ctrlDesc});
        rows.push_back({Tr(L, "Tela Cheia", "Toggle Fullscreen", "Pantalla completa", "Полный экран", "Plein écran", "Vollbild"), "X", false, nullptr, ctrlDesc});
        rows.push_back({Tr(L, "Sair Tela Cheia / Voltar", "Exit FS / Go Back", "Salir PC / Atrás", "Выход ПЭ / Назад", "Quitter PE / Retour", "Vollb. aus / Zurück"), "B", false, nullptr, ctrlDesc});
        rows.push_back({Tr(L, "Avançar / Voltar 10s", "Seek -10s / +10s", "Retroceder / Avanzar 10s", "Перемотка -10с / +10с", "Reculer / Avancer 10s", "-10s / +10s spulen"), "◀ / ▶", false, nullptr, ctrlDesc});
        rows.push_back({Tr(L, "Rolar página", "Scroll page", "Desplazar página", "Прокрутка страницы", "Défiler la page", "Seite scrollen"), "▲ / ▼", false, nullptr, ctrlDesc});
        rows.push_back({Tr(L, "Trocar entre abas", "Switch tabs", "Cambiar pestañas", "Смена вкладок", "Changer d'onglet", "Tabs wechseln"), "L1 / R1", false, nullptr, ctrlDesc});
        rows.push_back({Tr(L, "Trocar telas (Web cima/baixo)", "Swap screens (Web top/bottom)", "Invertir pantallas (Web arriba/abajo)", "Поменять экраны (Веб верх/низ)", "Inverser les écrans (Web haut/bas)", "Bildschirme tauschen (Web oben/unten)"),
                        "L1 + R1", false, nullptr,
                        Tr(L, "Inverte as telas: coloca a página web na tela de baixo (com toque direto) e a interface na tela de cima (controlável pelos botões).",
                           "Swaps the screens: puts the web page on the bottom touchscreen (direct touch) and the UI on the top screen (controlled by buttons).",
                           "Invierte las pantallas: pone la web en la pantalla táctil inferior (toque directo) y la interfaz arriba (con botones).",
                           "Меняет экраны местами: веб-страница внизу (сенсорное управление), интерфейс сверху (кнопками).",
                           "Inverse les écrans : affiche le web en bas (tactile direct) et l'interface en haut (aux boutons).",
                           "Tauscht die Bildschirme: Webseite unten (direkte Touch-Bedienung) und Oberfläche oben (Tastensteuerung).")});
        rows.push_back({Tr(L, "Apagar tela inferior", "Turn off bottom screen", "Apagar pantalla inferior", "Выкл. нижний экран", "Éteindre l'écran bas", "Unteren Bildsch. aus"), "L2", false, nullptr, ctrlDesc});
        rows.push_back({Tr(L, "Proporção do vídeo", "Cycle video aspect", "Proporción de video", "Формат видео", "Format vidéo", "Videoformat"), "R2", false, nullptr, ctrlDesc});
        rows.push_back({Tr(L, "Configurações", "Settings menu", "Menú de ajustes", "Меню настроек", "Menu réglages", "Einstellungen"), "START", false, nullptr, ctrlDesc});
        rows.push_back({Tr(L, "Sair do navegador", "Exit browser", "Salir del navegador", "Выход из браузера", "Quitter le navigateur", "Browser beenden"), "SELECT", false, nullptr, ctrlDesc});
    } else if (app.settingsSec == SettingsSection::Debug) {
        secTitle = "Debug";
        const char* uaLbl = (app.dbgUaMode == DebugUaMode::Linux)  ? "Linux"
                          : ((app.dbgUaMode == DebugUaMode::Safari) ? "Safari"
                          : ((app.dbgUaMode == DebugUaMode::Tv)     ? "TV"
                                                                    : "Auto"));
        rows.push_back({"User-Agent", uaLbl, true, [&](int dir) {
            int cur = static_cast<int>(app.dbgUaMode);
            app.dbgUaMode = static_cast<DebugUaMode>((cur + dir + 4) % 4);
            app.applySettingsToAllTabs(false);
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView && !app.currentTab()->url.empty()) {
                webkit_web_view_reload(app.currentTab()->webView);
            }
        }, Tr(L, "Força o User-Agent enviado aos sites: Auto (Linux no YouTube, Safari nos demais), Linux, Safari ou Smart TV.",
                 "Overrides the browser User-Agent: Auto (Linux on YouTube, Safari elsewhere), Linux, Safari or Smart TV.",
                 "Fuerza el User-Agent enviado a los sitios: Auto, Linux, Safari o Smart TV.",
                 "Переключает User-Agent: Auto (Linux для YouTube, Safari для остальных), Linux, Safari или Smart TV.",
                 "Force le User-Agent envoyé aux sites : Auto, Linux, Safari ou Smart TV.",
                 "Überschreibt den User-Agent: Auto, Linux, Safari oder Smart TV.")});
        const char* pwrLbl = (app.dbgPowerMode == PowerMode::MaxPerf)
                               ? Tr(L, "Desempenho", "Max Perf", "Rendimiento", "Макс.", "Performance", "Leistung")
                               : ((app.dbgPowerMode == PowerMode::Eco)
                                    ? Tr(L, "Economia", "Power Save", "Ahorro", "Эко", "Économie", "Eco")
                                    : "Auto");
        rows.push_back({Tr(L, "Perfil de Energia (CPU/GPU)", "Power Profile (CPU/GPU)", "Perfil de Energía", "Профиль питания", "Profil d'énergie", "Energieprofil"),
                        pwrLbl, true, [&](int dir) {
            int cur = static_cast<int>(app.dbgPowerMode);
            app.dbgPowerMode = static_cast<PowerMode>((cur + dir + 3) % 3);
            app.cpuBoost.applyMode(app.dbgPowerMode, SDL_GetTicks());
            app.saveSettings();
        }, Tr(L, "Auto reduz clocks em páginas paradas para não esquentar e sobe na hora ao rolar/ver vídeo; Desempenho trava no máximo; Economia prioriza bateria.",
                 "Auto idles clocks on static pages to stay cool and boosts instantly on scroll/video; Max Perf locks max clocks; Power Save prioritizes battery.",
                 "Auto reduce frecuencia en reposo para enfriar y sube al desplazarse o ver video.",
                 "Auto снижает частоты в простое и мгновенно ускоряет при прокрутке и видео.",
                 "Auto réduit la fréquence au repos pour refroidir et accélère lors du défilement/vidéo.",
                 "Auto senkt den Takt im Leerlauf gegen Wärme und boostet sofort beim Scrollen/Video.")});
        rows.push_back({Tr(L, "Monitor de desempenho", "Performance monitor", "Monitor de rendimiento", "Монитор ресурсов", "Moniteur de performances", "Leistungsmonitor"), app.showPerfMonitor ? onTxt : offTxt, true, [&](int) {
            app.showPerfMonitor = !app.showPerfMonitor;
            app.saveSettings();
        }, Tr(L, "Exibe o medidor de uso de CPU (%) e memória RAM livre/usada na barra de ferramentas.",
                 "Displays live CPU (%) and RAM usage in the toolbar.",
                 "Muestra el uso de CPU (%) y memoria RAM en la barra de herramientas.",
                 "Отображает загрузку ЦП (%) и использование ОЗУ на панели инструментов.",
                 "Affiche l'utilisation CPU (%) et RAM en direct dans la barre d'outils.",
                 "Zeigt CPU-Auslastung (%) und RAM-Nutzung live in der Symbolleiste an.")});
        rows.push_back({Tr(L, "Simular Perfil 1 GB (RG DS+)", "Simulate 1 GB Profile", "Simular Perfil 1 GB", "Профиль 1 ГБ (тест)", "Simuler profil 1 Go", "1 GB Profil simulieren"),
                        app.dbgForce1Gb ? onTxt : offTxt, true, [&](int) {
            app.dbgForce1Gb = !app.dbgForce1Gb;
            app.configureWebKitMemoryPressure();
            app.applyAdBlockState();
            app.applySettingsToAllTabs(false);
            app.saveSettings();
            app.showTopToast(Tr(L, "Reinicie para aplicar totalmente no processo principal",
                                "Restart to fully apply to main process",
                                "Reinicia para aplicar totalmente",
                                "Перезапустите для полного применения",
                                "Redémarrez pour tout appliquer",
                                "Neustart für vollständige Übernahme"), 2400);
        }, Tr(L, "Ativa o modo agressivo de economia de RAM do RG DS+ (1 GB) mesmo rodando em um RG DS de 3 GB.",
                 "Enables the aggressive 1 GB RG DS+ memory-saving profile even on a 3 GB RG DS.",
                 "Activa el perfil de ahorro de RAM de 1 GB del RG DS+ para pruebas.",
                 "Включает жёсткий режим экономии ОЗУ для RG DS+ (1 ГБ) на модели с 3 ГБ.",
                 "Active le profil d'économie de RAM 1 Go (RG DS+) même sur un RG DS 3 Go.",
                 "Aktiviert das strenge 1-GB-Sparprofil des RG DS+ auch auf einem 3-GB-Gerät.")});
        rows.push_back({Tr(L, "Forçar limpeza de RAM", "Force RAM Trim", "Forzar limpieza RAM", "Очистить ОЗУ сейчас", "Forcer nettoyage RAM", "RAM-Bereinigung"),
                        "▶", false, [&](int) {
            size_t before = GetMemAvailableMb();
            malloc_trim(0);
            if (app.dataManager) {
                webkit_website_data_manager_clear(
                    app.dataManager,
                    static_cast<WebKitWebsiteDataTypes>(WEBKIT_WEBSITE_DATA_MEMORY_CACHE),
                    0, nullptr, nullptr, nullptr
                );
            }
            size_t after = GetMemAvailableMb();
            char msg[96];
            std::snprintf(msg, sizeof(msg), "Trim: %zu MB -> %zu MB livres", before, after);
            app.showTopToast(msg, 2400);
        }, Tr(L, "Libera imediatamente buffers de memória do WebKit e força o sistema a devolver RAM não utilizada.",
                 "Immediately purges WebKit in-memory caches and trims unused heap allocations.",
                 "Libera inmediatamente la caché en memoria de WebKit y devuelve RAM al sistema.",
                 "Немедленно очищает кэш WebKit в ОЗУ и освобождает неиспользуемую память.",
                 "Vide immédiatement le cache mémoire WebKit et libère la RAM inutilisée.",
                 "Leert sofort den WebKit-Speichercache und gibt ungenutzten RAM frei.")});
        rows.push_back({Tr(L, "Reabrir Boas-vindas", "Reopen Welcome Guide", "Reabrir Bienvenida", "Открыть приветствие", "Rouvrir l'accueil", "Willkommen erneut"),
                        "▶", false, [&](int) {
            app.welcomeStep = 0;
            app.welcomeStepStartMs = SDL_GetTicks();
            app.showWelcome = true;
            app.mode = DeckMode::Keyboard;
        }, Tr(L, "Abre novamente o assistente inicial de configuração do BananaBrowser.",
                 "Reopens the BananaBrowser first-time setup wizard.",
                 "Abre de nuevo el asistente de configuración inicial.",
                 "Повторно открывает мастер первоначальной настройки BananaBrowser.",
                 "Rouvre l'assistant de configuration initiale de BananaBrowser.",
                 "Öffnet den Einrichtungsassistenten von BananaBrowser erneut.")});

        char profBuf[32], freeBuf[48], rssBuf[64];
        std::snprintf(profBuf, sizeof(profBuf), "%s", app.isProfile1Gb() ? "1GB-RGDS+" : "3GB-RGDS");
        std::snprintf(freeBuf, sizeof(freeBuf), "%zu / %zu MB", GetMemAvailableMb(), app.totalRamMb);
        std::snprintf(rssBuf, sizeof(rssBuf), "Total %d MB (Web %zu MB)",
                      ReadBrowserRssMb(), GetWpeWebProcessRssMb());
        rows.push_back({Tr(L, "Perfil ativo", "Active profile", "Perfil activo", "Профиль", "Profil actif", "Aktives Profil"), profBuf, false, nullptr,
                        Tr(L, "Perfil de memória detectado automaticamente pelo total de RAM do console.",
                              "Hardware memory profile automatically selected from total system RAM.",
                              "Perfil de memoria detectado automáticamente según la RAM.",
                              "Профиль памяти, выбранный автоматически по объёму ОЗУ.",
                              "Profil mémoire sélectionné automatiquement selon la RAM totale.",
                              "Automatisch erkanntes Speicherprofil anhand des Gesamtspeichers.")});
        rows.push_back({Tr(L, "RAM Livre / Total", "Free / Total RAM", "RAM Libre / Total", "ОЗУ Свободно/Всего", "RAM Libre / Total", "RAM Frei / Gesamt"), freeBuf, false, nullptr,
                        Tr(L, "Quantidade de memória RAM disponível no sistema operacional neste momento.",
                              "Available vs total system RAM reported by the Linux kernel.",
                              "Memoria RAM disponible frente al total del sistema.",
                              "Доступный и общий объём оперативной памяти системы.",
                              "Mémoire RAM disponible par rapport à la RAM totale du système.",
                              "Aktuell verfügbarer vs. gesamter Arbeitsspeicher des Systems.")});
        rows.push_back({"Browser RSS", rssBuf, false, nullptr,
                        Tr(L, "Consumo real de memória física (RSS) da interface somada ao processo WebKit.",
                              "Live physical memory (RSS) used by the browser UI and WPEWebProcess combined.",
                              "Consumo real de RAM física del navegador y del motor WebKit.",
                              "Фактическое потребление ОЗУ (RSS) интерфейсом и процессом WebKit.",
                              "Consommation réelle de RAM (RSS) de l'interface et du moteur WebKit.",
                              "Tatsächlicher RAM-Verbrauch (RSS) von Oberfläche und WebKit-Prozess.")});
    } else {
        secTitle = str.secAbout;
        char wkVer[64], dispBuf[64], ramBuf[64];
        std::snprintf(wkVer, sizeof(wkVer), "WPE %u.%u.%u", webkit_get_major_version(), webkit_get_minor_version(), webkit_get_micro_version());
        std::snprintf(dispBuf, sizeof(dispBuf), "%dx%d (x2)", g_panelW, g_panelH);
        std::snprintf(ramBuf, sizeof(ramBuf), "%zu MB", app.totalRamMb);
        rows.push_back({"BananaBrowser", kAppVersion, false, nullptr,
                        Tr(L, "Versão instalada do navegador BananaBrowser para RG DS e RG DS+.",
                              "Installed version of BananaBrowser for RG DS and RG DS+.",
                              "Versión instalada de BananaBrowser.",
                              "Установленная версия BananaBrowser.",
                              "Version installée de BananaBrowser.",
                              "Installierte Version von BananaBrowser.")});
        rows.push_back({"Engine", wkVer, false, nullptr,
                        Tr(L, "Versão do motor de renderização web WPEWebKit em uso.",
                              "WPEWebKit web rendering engine version currently running.",
                              "Versión del motor web WPEWebKit en uso.",
                              "Версия веб-движка WPEWebKit.",
                              "Version du moteur de rendu web WPEWebKit.",
                              "Version der verwendeten WPEWebKit-Engine.")});
        rows.push_back({"GPU", TruncateUtf8(app.glRendererStr, 26), false, nullptr,
                        Tr(L, "Acelerador gráfico OpenGL ES / Panfrost usado para renderizar páginas e vídeos.",
                              "OpenGL ES / Panfrost graphics renderer used for pages and video.",
                              "Renderizador gráfico OpenGL ES / Panfrost.",
                              "Графический ускоритель OpenGL ES / Panfrost.",
                              "Accélérateur graphique OpenGL ES / Panfrost.",
                              "OpenGL-ES-/Panfrost-Grafikrenderer.")});
        rows.push_back({Tr(L, "Painéis", "Panels", "Paneles", "Экраны", "Écrans", "Bildschirme"), dispBuf, false, nullptr,
                        Tr(L, "Resolução nativa detectada para cada uma das duas telas do console.",
                              "Native display resolution detected for each of the two handheld panels.",
                              "Resolución nativa detectada en cada una de las dos pantallas.",
                              "Нативное разрешение каждого из двух экранов консоли.",
                              "Résolution native détectée pour chacun des deux écrans.",
                              "Native Auflösung der beiden Konsolen-Bildschirme.")});
        rows.push_back({"RAM", ramBuf, false, nullptr,
                        Tr(L, "Memória RAM física total detectada no dispositivo.",
                              "Total physical system RAM detected on this handheld.",
                              "Memoria RAM física total detectada en el dispositivo.",
                              "Общий объём физической ОЗУ устройства.",
                              "Mémoire RAM physique totale détectée sur la console.",
                              "Erkannter physischer Gesamtspeicher des Geräts.")});
        rows.push_back({Tr(L, "Novidades da versão", "What's New", "Novedades", "Что нового", "Nouveautés", "Neuigkeiten"),
                        "▶", false, [&](int) {
            app.showWhatsNew = true;
            app.mode = DeckMode::Keyboard;
            app.markTopDirty(3);
            app.markBottomDirty(3);
        }, Tr(L, "Exibe a lista de novos recursos, melhorias e correções desta versão.",
                 "Shows the list of new features, improvements, and fixes in this release.",
                 "Muestra la lista de novedades y correcciones de esta versión.",
                 "Показывает список новых функций и исправлений этой версии.",
                 "Affiche la liste des nouveautés et correctifs de cette version.",
                 "Zeigt alle neuen Funktionen und Korrekturen dieser Version.")});
    }

    const int nRows = static_cast<int>(rows.size());
    bool scrollSel = false;
    if (app.menuNavDelta != 0 && nRows > 0) {
        app.settingsRowIdx = (app.settingsRowIdx + app.menuNavDelta + nRows) % nRows;
        app.menuNavDelta = 0;
        scrollSel = true;
    } else {
        app.menuNavDelta = 0;
    }
    app.settingsRowIdx = (nRows > 0) ? std::clamp(app.settingsRowIdx, 0, nRows - 1) : 0;

    if (app.menuValDelta != 0 && nRows > 0 && rows[app.settingsRowIdx].onStep) {
        rows[app.settingsRowIdx].onStep(app.menuValDelta);
        app.markBottomDirty(3);
    }
    app.menuValDelta = 0;

    if (app.menuActivate && nRows > 0 && rows[app.settingsRowIdx].onStep) {
        app.menuActivate = false;
        rows[app.settingsRowIdx].onStep(+1);
        app.markBottomDirty(3);
    } else {
        app.menuActivate = false;
    }

    // Update Top Screen card for currently focused option in Level 2
    {
        int iconKind = 2;
        if (app.settingsSec == SettingsSection::Browsing) iconKind = 0;
        else if (app.settingsSec == SettingsSection::Appearance) iconKind = 1;
        else if (app.settingsSec == SettingsSection::General) iconKind = 2;
        else if (app.settingsSec == SettingsSection::Privacy) iconKind = 3;
        else if (app.settingsSec == SettingsSection::Controls) iconKind = 4;
        else if (app.settingsSec == SettingsSection::Debug) iconKind = 5;
        else if (app.settingsSec == SettingsSection::About) iconKind = 6;
        app.settingsTopIconKind = iconKind;
        app.settingsTopBread = secTitle;
        if (nRows > 0) {
            app.settingsTopTitle = rows[app.settingsRowIdx].label;
            app.settingsTopSub = rows[app.settingsRowIdx].val;
            app.settingsTopDesc = !rows[app.settingsRowIdx].desc.empty()
                ? rows[app.settingsRowIdx].desc
                : Tr(L,
                    "Use D-Pad ◀ / ▶ ou toque na opção para ajustar. Pressione B para voltar às categorias.",
                    "Use D-Pad ◀ / ▶ or tap the option to adjust. Press B to return to categories.",
                    "Usa D-Pad ◀ / ▶ o toca la opción para ajustar. Pulsa B para volver.",
                    "Нажмите ◀ / ▶ или коснитесь пункта для настройки. B — назад к разделам.",
                    "Utilisez ◀ / ▶ ou touchez l'option pour régler. B pour revenir.",
                    "Nutze ◀ / ▶ oder tippe zum Anpassen. B zum Zurückkehren.");
        }
    }

    DrawBananaMenuHeader(app, secTitle, app.settingsRowIdx + 1, nRows);
    ImGui::Dummy(ImVec2(0, Sx(3.0f)));

    const float listH = std::max(Sx(100.0f), ImGui::GetContentRegionAvail().y - footerH - Sx(6.0f));
    ImGui::BeginChild("SettingsRows", ImVec2(0, listH), false);
    HandleTouchDragScroll(app, true, false);

    for (int i = 0; i < nRows; ++i) {
        ImGui::PushID(800 + i);
        int tog = -1;
        if (rows[i].onStep) {
            if (rows[i].val == onTxt) tog = 1;
            else if (rows[i].val == offTxt) tog = 0;
        }
        int dir = DrawBananaOptionRow(app, i, app.settingsRowIdx, "##opt_row",
                                      rows[i].label.c_str(), rows[i].val.c_str(), rows[i].arrows, scrollSel, tog);
        if (dir != 0 && rows[i].onStep) {
            rows[i].onStep(dir);
            app.markBottomDirty(3);
        }
        ImGui::PopID();
    }
    ImGui::EndChild();

    // BananaOS Footer Strip: [B] Back  ...  [A] Change (matches BananaOS Screenshot 2!)
    const float subMaxX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    if (DrawBananaHintChip(app, "##st_back_cat", "B", backTxt, footerH)) {
        app.settingsInCategory = false;
    }
    if (nRows > 0 && rows[app.settingsRowIdx].onStep) {
        float chgW = Sx(132.0f);
        ImGui::SameLine(std::max(ImGui::GetCursorPosX() + Sx(8.0f), subMaxX - chgW));
        if (DrawBananaHintChip(app, "##st_chg", "A", Tr(L, "Alterar", "Change", "Cambiar", "Изменить", "Modifier", "Ändern"), footerH, true)) {
            rows[app.settingsRowIdx].onStep(+1);
            app.markBottomDirty(3);
        }
    }
}

static void FinishWelcomeOnboarding(AppState& app) {
    app.welcomeVer = AppState::kWelcomeTargetVer;
    app.lastSeenVer = kAppVersion;
    app.showWelcome = false;
    app.showWhatsNew = false;
    app.welcomeReturnAfterName = false;
    app.applySettingsToAllTabs(false);
    app.applyAdBlockState();
    app.saveSettings();
    app.markTopDirty(3);
    app.markBottomDirty(3);
}

static void DismissWhatsNew(AppState& app) {
    app.lastSeenVer = kAppVersion;
    app.showWhatsNew = false;
    app.saveSettings();
    app.markTopDirty(3);
    app.markBottomDirty(3);
}

void DrawWhatsNewBottom(AppState& app) {
    const Lang L = app.lang;
    const BananaPalette pal = GetEffectivePalette(app);
    const bool dark = app.isDarkUi();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* fBold = app.fontBold ? app.fontBold : ImGui::GetFont();
    ImFont* fReg  = app.fontRegular ? app.fontRegular : ImGui::GetFont();

    const float fullW = ImGui::GetContentRegionAvail().x;
    const float hdrH = Sx(34.0f);
    {
        ImVec2 p = ImGui::GetCursorScreenPos();
        DrawBananaBox(dl, p, ImVec2(p.x + fullW, p.y + hdrH), Sx(10.0f),
                      pal.panelBand, pal.panelBody, pal.panelLow, pal.edge, pal.shadow, 1.7f);
        char hdr[64];
        std::snprintf(hdr, sizeof(hdr), "%s — v%s",
                      Tr(L, "Novidades", "What's New", "Novedades", "Что нового", "Nouveautés", "Neuigkeiten"),
                      kAppVersion);
        ImVec2 hs = fBold->CalcTextSizeA(Sx(16.0f), FLT_MAX, 0.0f, hdr);
        dl->AddText(fBold, Sx(16.0f),
                    ImVec2(p.x + Sx(14.0f), p.y + (hdrH - hs.y) * 0.5f),
                    ImGui::ColorConvertFloat4ToU32(pal.ink), hdr);
        ImGui::Dummy(ImVec2(fullW, hdrH));
    }

    ImGui::Dummy(ImVec2(0, Sx(4.0f)));
    const float footerH = Sx(38.0f);
    const float bodyH = std::max(Sx(120.0f), ImGui::GetContentRegionAvail().y - footerH - Sx(8.0f));
    ImGui::BeginChild("WhatsNewBody", ImVec2(fullW, bodyH), false);
    HandleTouchDragScroll(app, true, false);
    if (std::abs(app.whatsNewScrollDelta) > 0.1f) {
        ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + app.whatsNewScrollDelta, 0.0f, ImGui::GetScrollMaxY()));
        app.whatsNewScrollDelta = 0.0f;
    }

    enum class WnKind { Perf, New, Fix };
    struct WnItem { WnKind kind; const char* text; };
    const WnItem items[] = {
        {WnKind::Fix,  Tr(L, "Corrigidos crashes no RG DS+ (1 GB) ao iniciar e ao trocar de site (Issue #1).",
                             "Fixed RG DS+ (1 GB) crashes on startup and domain switching (Issue #1).",
                             "Corregidos cierres en RG DS+ (1 GB) al iniciar y cambiar de sitio (Issue #1).",
                             "Исправлены вылеты на RG DS+ (1 ГБ) при запуске и смене сайта (Issue #1).",
                             "Corrigé les crashs sur RG DS+ (1 Go) au démarrage et changement de site (Issue #1).",
                             "Abstürze auf RG DS+ (1 GB) beim Start und Seitenwechsel behoben (Issue #1).")},
        {WnKind::Perf, Tr(L, "No modo 1 GB, o processo web agora só recicla quando a RAM realmente está baixa.",
                             "In 1 GB mode, the web process now recycles only under real low-RAM pressure.",
                             "En modo 1 GB, el proceso web ahora solo se recicla si queda poca RAM.",
                             "В режиме 1 ГБ веб-процесс теперь перезапускается только при нехватке ОЗУ.",
                             "En mode 1 Go, le processus web ne se recycle plus que si la RAM est basse.",
                             "Im 1-GB-Modus wird der Web-Prozess nur noch bei echtem RAM-Mangel recycelt.")},
        {WnKind::New,  Tr(L, "Nova tela local de recuperação de aba e modo seguro automático (--safe-mode).",
                             "New local tab recovery screen and automatic safe-mode fallback (--safe-mode).",
                             "Nueva pantalla local de recuperación de pestaña y modo seguro (--safe-mode).",
                             "Новый экран восстановления вкладки и авто-переход в безопасный режим (--safe-mode).",
                             "Nouvel écran de récupération d'onglet et mode sans échec auto (--safe-mode).",
                             "Neuer Tab-Wiederherstellungsbildschirm und Auto-Safe-Mode (--safe-mode).")},
        {WnKind::Perf, Tr(L, "Proteção por geração nos buffers DMA-BUF e máquina de estados por aba.",
                             "Generation-guarded DMA-BUF frame lifecycle and per-tab state machine.",
                             "Protección por generación en buffers DMA-BUF y máquina de estados por pestaña.",
                             "Защита буферов DMA-BUF по поколениям и машина состояний вкладок.",
                             "Protection par génération des buffers DMA-BUF et machine d'états par onglet.",
                             "Generationsschutz für DMA-BUF-Puffer und Zustandsmaschine pro Tab.")}
    };

    const float listW = ImGui::GetContentRegionAvail().x;
    const float tagW = Sx(56.0f);
    const float padX = Sx(10.0f);
    const float padY = Sx(8.0f);
    const float textXOff = padX + tagW + Sx(10.0f);
    const float wrapW = std::max(Sx(100.0f), listW - textXOff - padX);

    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); ++i) {
        if (i > 0) ImGui::Dummy(ImVec2(0, Sx(6.0f) - ImGui::GetStyle().ItemSpacing.y));
        const char* tagTxt = (items[i].kind == WnKind::Perf) ? "PERF"
                           : ((items[i].kind == WnKind::New)
                                ? Tr(L, "NOVO", "NEW", "NUEVO", "НОВОЕ", "NEUF", "NEU")
                                : "FIX");
        ImVec4 tagBg = (items[i].kind == WnKind::Perf) ? ImVec4(0.16f, 0.58f, 0.88f, 1.0f)
                     : ((items[i].kind == WnKind::New) ? ImVec4(0.20f, 0.66f, 0.36f, 1.0f)
                                                       : ImVec4(0.86f, 0.48f, 0.16f, 1.0f));
        ImVec2 ts = fReg->CalcTextSizeA(Sx(14.5f), FLT_MAX, wrapW, items[i].text);
        float cardH = std::max(Sx(42.0f), ts.y + padY * 2.0f);
        ImVec2 p = ImGui::GetCursorScreenPos();
        DrawBananaBox(dl, p, ImVec2(p.x + listW, p.y + cardH), Sx(9.0f),
                      pal.panelBand, pal.panelBody, pal.panelLow, pal.edge, pal.shadow, 1.5f);
        float tagH = Sx(22.0f);
        ImVec2 tMin(p.x + padX, p.y + (cardH - tagH) * 0.5f);
        ImVec2 tMax(tMin.x + tagW, tMin.y + tagH);
        dl->AddRectFilled(tMin, tMax, ImGui::ColorConvertFloat4ToU32(tagBg), Sx(6.0f));
        ImVec2 tagSz = fBold->CalcTextSizeA(Sx(12.0f), FLT_MAX, 0.0f, tagTxt);
        dl->AddText(fBold, Sx(12.0f),
                    ImVec2(tMin.x + (tagW - tagSz.x) * 0.5f, tMin.y + (tagH - tagSz.y) * 0.5f),
                    IM_COL32(255, 255, 255, 255), tagTxt);
        dl->AddText(fReg, Sx(14.5f),
                    ImVec2(p.x + textXOff, p.y + (cardH - ts.y) * 0.5f),
                    ImGui::ColorConvertFloat4ToU32(dark ? pal.ink : pal.ink),
                    items[i].text, nullptr, wrapW);
        ImGui::Dummy(ImVec2(listW, cardH));
    }

    ImGui::EndChild();

    const float btnW = Sx(172.0f);
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), (fullW - btnW) * 0.5f));
    if (DrawBananaHintChip(app, "##wn_ok", "A",
                           Tr(L, "Continuar", "Continue", "Continuar", "Продолжить", "Continuer", "Weiter"),
                           footerH, true)) {
        DismissWhatsNew(app);
    }
}

void DrawWelcomeBottom(AppState& app) {
    const Lang L = app.lang;
    const BananaPalette pal = GetEffectivePalette(app);
    const ActiveAccent acc = GetActiveAccent(app);
    const bool dark = app.isDarkUi();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* fBold = app.fontBold ? app.fontBold : ImGui::GetFont();
    ImFont* fReg  = app.fontRegular ? app.fontRegular : ImGui::GetFont();

    const float fullW = ImGui::GetContentRegionAvail().x;
    const float fullH = ImGui::GetContentRegionAvail().y;

    // Screen 0: Boot Splash ("Press START")
    if (app.welcomeStep == 0) {
        if (ImGui::InvisibleButton("##w_boot_tap", ImVec2(fullW, fullH))) {
            app.welcomeStep = 1;
            app.welcomeStepStartMs = SDL_GetTicks();
            app.markBottomDirty(3);
        }
        float pulse = 0.55f + 0.45f * std::sin(SDL_GetTicks() * 0.004f);
        const char* pressTxt = Tr(L, "Pressione START", "Press START", "Pulsa START", "Нажмите START", "Appuyez sur START", "Drücke START");
        ImVec2 ts = fBold->CalcTextSizeA(Sx(22.0f), FLT_MAX, 0.0f, pressTxt);
        ImVec2 wMin = ImGui::GetWindowPos();
        ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(pal.ink.x, pal.ink.y, pal.ink.z, pulse));
        dl->AddText(fBold, Sx(22.0f),
                    ImVec2(wMin.x + (static_cast<float>(g_panelW) - ts.x) * 0.5f,
                           wMin.y + (static_cast<float>(g_panelH) - ts.y) * 0.5f),
                    col, pressTxt);
        return;
    }

    // Header: 5 progress segments + Pular button
    const float hdrH = Sx(34.0f);
    const float skipW = Sx(96.0f);
    {
        ImVec2 p = ImGui::GetCursorScreenPos();
        const float pillsAreaW = fullW - skipW - Sx(10.0f);
        const float pillGap = Sx(7.0f);
        const float pillW = (pillsAreaW - pillGap * 4.0f) / 5.0f;
        const float pillH = Sx(8.0f);
        const float py = p.y + (hdrH - pillH) * 0.5f;
        for (int i = 0; i < 5; ++i) {
            ImVec2 a(p.x + i * (pillW + pillGap), py);
            ImVec2 b(a.x + pillW, py + pillH);
            bool doneOrCur = (i < app.welcomeStep);
            ImU32 col = doneOrCur ? ImGui::ColorConvertFloat4ToU32(acc.color)
                                  : (dark ? IM_COL32(255, 255, 255, 36) : IM_COL32(0, 0, 0, 28));
            dl->AddRectFilled(a, b, col, Sx(4.0f));
        }
        ImGui::Dummy(ImVec2(pillsAreaW, hdrH));
        ImGui::SameLine(0.0f, Sx(10.0f));
        if (DrawGlassButton(app, Tr(L, "Pular##w_skip", "Skip##w_skip", "Omitir##w_skip", "Пропуск##w_skip", "Passer##w_skip", "Überspr.##w_skip"),
                            ImVec2(skipW, hdrH), BtnStyle::Primary)) {
            FinishWelcomeOnboarding(app);
            return;
        }
    }

    const float footerH = Sx(38.0f);
    const float bodyH = std::max(Sx(120.0f), ImGui::GetContentRegionAvail().y - footerH - Sx(8.0f));
    ImGui::BeginChild("WelcomeBody", ImVec2(fullW, bodyH), false);
    HandleTouchDragScroll(app, true, false);

    if (app.welcomeStep == 1) {
        // Step 1/5: 2x3 Language Grid with Flags
        struct LangOpt { Lang code; const char* name; };
        static const LangOpt kLangs[6] = {
            {Lang::PtBr, "Português"},
            {Lang::En,   "English"},
            {Lang::Es,   "Español"},
            {Lang::Ru,   "Русский"},
            {Lang::Fr,   "Français"},
            {Lang::De,   "Deutsch"}
        };
        const float colGap = Sx(10.0f);
        const float rowGap = Sx(10.0f);
        const float btnW = (fullW - colGap) * 0.5f;
        const float btnH = std::min(Sx(74.0f), std::floor((bodyH - rowGap * 2.0f - Sx(12.0f)) / 3.0f));
        ImGui::Dummy(ImVec2(0, Sx(4.0f)));
        for (int i = 0; i < 6; ++i) {
            if (i % 2 == 1) ImGui::SameLine(0.0f, colGap);
            else if (i > 0) ImGui::Dummy(ImVec2(0, rowGap - ImGui::GetStyle().ItemSpacing.y));
            ImGui::PushID(100 + i);
            bool sel = (app.lang == kLangs[i].code);
            ImVec2 pos = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##w_lang", ImVec2(btnW, btnH))) {
                app.lang = kLangs[i].code;
                app.kbLayer = (app.lang == Lang::Ru) ? KbLayer::Cyrillic : KbLayer::Alpha;
                app.applyWebContextLang();
                app.saveSettings();
                app.markBottomDirty(3);
            }
            ImVec4 bBody = sel ? acc.color : pal.panelBody;
            ImVec4 bBand = sel ? MixColor(acc.color, ImVec4(1, 1, 1, 1), 0.24f) : pal.panelBand;
            ImVec4 bLow  = sel ? MixColor(acc.color, ImVec4(0, 0, 0, 1), 0.32f) : pal.panelLow;
            DrawBananaBox(dl, pos, ImVec2(pos.x + btnW, pos.y + btnH), Sx(10.0f), bBand, bBody, bLow, pal.edge, pal.shadow, sel ? 2.4f : 1.7f);
            if (app.welcomeFocusIdx == i) {
                dl->AddRect(ImVec2(pos.x - Sx(2.0f), pos.y - Sx(2.0f)), ImVec2(pos.x + btnW + Sx(2.0f), pos.y + btnH + Sx(2.0f)),
                            ImGui::ColorConvertFloat4ToU32(pal.ink), Sx(11.0f), 0, Sx(2.2f));
            }
            float fw = Sx(34.0f), fh = Sx(22.0f);
            DrawLangFlagIcon(dl, ImVec2(pos.x + Sx(16.0f), pos.y + (btnH - fh) * 0.5f), ImVec2(fw, fh), kLangs[i].code);
            ImU32 tCol = ImGui::ColorConvertFloat4ToU32(sel ? acc.textOnAccent : pal.ink);
            ImVec2 ts = fBold->CalcTextSizeA(Sx(17.5f), FLT_MAX, 0.0f, kLangs[i].name);
            dl->AddText(fBold, Sx(17.5f), ImVec2(pos.x + Sx(16.0f) + fw + Sx(12.0f), pos.y + (btnH - ts.y) * 0.5f), tCol, kLangs[i].name);
            ImGui::PopID();
        }
    } else if (app.welcomeStep == 2) {
        // Step 2/5: Nickname ("Me chamo: ..." + "Sem nome" button + Embedded Keyboard)
        const float boxH = Sx(36.0f);
        const float noNameW = Sx(118.0f);
        const float boxW = fullW - noNameW - Sx(8.0f);
        ImVec2 bMin = ImGui::GetCursorScreenPos();
        ImVec2 bMax(bMin.x + boxW, bMin.y + boxH);
        DrawBananaBox(dl, bMin, bMax, Sx(9.0f), pal.panelBand, pal.panelBody, pal.panelLow, acc.color, pal.shadow, 2.0f);

        std::string prefix = Tr(L, "Me chamo: ", "My name: ", "Me llamo: ", "Меня зовут: ", "Je m'appelle : ", "Ich heiße: ");
        std::string disp = prefix + (app.userName.empty() ? std::string("...") : app.userName);
        ImVec2 ts = fBold->CalcTextSizeA(Sx(15.5f), FLT_MAX, 0.0f, disp.c_str());
        dl->PushClipRect(ImVec2(bMin.x + Sx(8.0f), bMin.y), ImVec2(bMax.x - Sx(8.0f), bMax.y), true);
        dl->AddText(fBold, Sx(15.5f), ImVec2(bMin.x + Sx(12.0f), bMin.y + (boxH - ts.y) * 0.5f),
                    ImGui::ColorConvertFloat4ToU32(app.userName.empty() ? pal.muted : pal.ink), disp.c_str());
        dl->PopClipRect();
        ImGui::Dummy(ImVec2(boxW, boxH));
        ImGui::SameLine(0.0f, Sx(8.0f));
        if (DrawGlassButton(app, Tr(L, "Sem nome##w_nonm", "No name##w_nonm", "Sin nombre##w_nonm",
                                    "Без имени##w_nonm", "Sans nom##w_nonm", "Ohne Namen##w_nonm"),
                            ImVec2(noNameW, boxH), app.userName.empty() ? BtnStyle::Primary : BtnStyle::Secondary)) {
            app.userName.clear();
            app.saveSettings();
            app.markBottomDirty(3);
        }
        ImGui::Dummy(ImVec2(0, Sx(4.0f)));
        const float kbH = std::max(Sx(130.0f), ImGui::GetContentRegionAvail().y - Sx(2.0f));
        DrawKeyboardGrid(app, fullW, kbH);
    } else if (app.welcomeStep == 3) {
        // Step 3/5: Appearance (3 clean arrow rows: Theme, Accent Color, Adaptive Site Color)
        const char* onTxt  = Tr(L, "Ligado", "On", "Activado", "Вкл", "Activé", "Ein");
        const char* offTxt = Tr(L, "Desligado", "Off", "Desactivado", "Выкл", "Désactivé", "Aus");
        const char* thName = app.isDarkUi()
            ? Tr(L, "Escuro", "Dark", "Oscuro", "Тёмная", "Sombre", "Dunkel")
            : Tr(L, "Claro", "Light", "Claro", "Светлая", "Clair", "Hell");
        const char* acName = (L == Lang::PtBr) ? kAccents[app.accentIdx].namePt : kAccents[app.accentIdx].nameEn;

        struct WOpt { std::string label; std::string val; std::function<void(int)> step; };
        std::vector<WOpt> opts;
        opts.push_back({Tr(L, "Tema", "Theme", "Tema", "Тема", "Thème", "Design"), thName, [&](int) {
            app.theme = app.isDarkUi() ? ThemeMode::Light : ThemeMode::Dark;
            app.saveSettings();
        }});
        opts.push_back({Tr(L, "Cor de destaque", "Accent color", "Color de acento", "Акцент", "Couleur", "Akzentfarbe"), acName, [&](int dir) {
            app.accentIdx = (app.accentIdx + dir + kAccentCount) % kAccentCount;
            app.saveSettings();
        }});
        opts.push_back({Tr(L, "Cor adaptativa do site", "Adaptive site color", "Color adaptativo",
                           "Адаптивный цвет", "Couleur adaptative", "Adaptive Farbe"),
                        app.adaptiveSiteColor ? onTxt : offTxt, [&](int) {
            app.adaptiveSiteColor = !app.adaptiveSiteColor;
            app.saveSettings();
        }});

        app.settingsRowIdx = std::clamp(app.settingsRowIdx, 0, 2);
        ImGui::Dummy(ImVec2(0, Sx(6.0f)));
        for (int i = 0; i < 3; ++i) {
            ImGui::PushID(200 + i);
            int dir = DrawBananaOptionRow(app, i, app.settingsRowIdx, "##w_theme_row",
                                          opts[i].label.c_str(), opts[i].val.c_str(), true, false);
            if (dir != 0) {
                app.settingsRowIdx = i;
                opts[i].step(dir);
                app.markBottomDirty(3);
            }
            ImGui::PopID();
            ImGui::Dummy(ImVec2(0, Sx(6.0f)));
        }
        ImGui::TextWrapped("%s", Tr(L, "Cor adaptativa: ajusta a barra e o teclado à cor de cada site.",
                                    "Adaptive color: matches toolbar and keyboard to each website.",
                                    "Color adaptativo: ajusta barra y teclado al color de cada sitio.",
                                    "Адаптивный цвет: панель и клавиатура подстраиваются под сайт.",
                                    "Couleur adaptative : accorde barre et clavier à chaque site.",
                                    "Adaptive Farbe: passt Leiste und Tastatur jeder Website an."));
    } else if (app.welcomeStep == 4) {
        // Step 4/5: Navigation (Search Engine 2x2 with Logos | Left: Mobile/Desktop | Right: AdBlock)
        ImGui::TextColored(pal.muted, "%s", Tr(L, "Mecanismo de busca", "Search engine", "Motor de búsqueda",
                                               "Поисковик", "Moteur de recherche", "Suchmaschine"));
        const float colGap = Sx(8.0f);
        const float halfW = (fullW - colGap) * 0.5f;
        struct EngOpt { SearchEngine eng; const char* name; };
        static const EngOpt kEngs[4] = {
            {SearchEngine::Brave,      "Brave Search"},
            {SearchEngine::DuckDuckGo, "DuckDuckGo"},
            {SearchEngine::DdgLite,    "DuckDuckGo Lite"},
            {SearchEngine::Google,     "Google"}
        };
        const float eBtnH = Sx(40.0f);
        for (int i = 0; i < 4; ++i) {
            if (i % 2 == 1) ImGui::SameLine(0.0f, colGap);
            ImGui::PushID(300 + i);
            bool sel = (app.searchEngine == kEngs[i].eng);
            ImVec2 pos = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##w_eng", ImVec2(halfW, eBtnH))) {
                app.searchEngine = kEngs[i].eng;
                app.saveSettings();
                app.markBottomDirty(3);
            }
            ImVec4 bBody = sel ? acc.color : pal.panelBody;
            ImVec4 bBand = sel ? MixColor(acc.color, ImVec4(1, 1, 1, 1), 0.24f) : pal.panelBand;
            ImVec4 bLow  = sel ? MixColor(acc.color, ImVec4(0, 0, 0, 1), 0.32f) : pal.panelLow;
            DrawBananaBox(dl, pos, ImVec2(pos.x + halfW, pos.y + eBtnH), Sx(8.0f), bBand, bBody, bLow, pal.edge, pal.shadow, sel ? 2.2f : 1.5f);
            if (app.welcomeFocusIdx == i) {
                dl->AddRect(ImVec2(pos.x - Sx(2.0f), pos.y - Sx(2.0f)), ImVec2(pos.x + halfW + Sx(2.0f), pos.y + eBtnH + Sx(2.0f)),
                            ImGui::ColorConvertFloat4ToU32(pal.ink), Sx(9.0f), 0, Sx(2.0f));
            }
            DrawSearchLogoIcon(dl, ImVec2(pos.x + Sx(22.0f), pos.y + eBtnH * 0.5f), Sx(11.0f), kEngs[i].eng);
            ImU32 tCol = ImGui::ColorConvertFloat4ToU32(sel ? acc.textOnAccent : pal.ink);
            ImVec2 ts = fBold->CalcTextSizeA(Sx(15.0f), FLT_MAX, 0.0f, kEngs[i].name);
            dl->AddText(fBold, Sx(15.0f), ImVec2(pos.x + Sx(40.0f), pos.y + (eBtnH - ts.y) * 0.5f), tCol, kEngs[i].name);
            ImGui::PopID();
        }

        ImGui::Dummy(ImVec2(0, Sx(6.0f)));
        // Bottom 2 columns: Left = Modo do site (Mobile / Desktop), Right = Ativar o Adblock?
        float startY = ImGui::GetCursorScreenPos().y;
        ImGui::BeginGroup();
        ImGui::TextColored(pal.muted, "%s", Tr(L, "Modo do site", "Site mode", "Modo del sitio", "Режим сайта", "Mode du site", "Seitenmodus"));
        const float mBtnH = Sx(42.0f);
        for (int mi = 0; mi < 2; ++mi) {
            ImGui::PushID(340 + mi);
            bool isMob = (mi == 0);
            bool sel = (app.mobileMode == isMob);
            ImVec2 pos = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##w_mode", ImVec2(halfW, mBtnH))) {
                app.mobileMode = isMob;
                app.saveSettings();
                app.markBottomDirty(3);
            }
            ImVec4 bBody = sel ? acc.color : pal.panelBody;
            ImVec4 bBand = sel ? MixColor(acc.color, ImVec4(1, 1, 1, 1), 0.24f) : pal.panelBand;
            ImVec4 bLow  = sel ? MixColor(acc.color, ImVec4(0, 0, 0, 1), 0.32f) : pal.panelLow;
            DrawBananaBox(dl, pos, ImVec2(pos.x + halfW, pos.y + mBtnH), Sx(8.0f), bBand, bBody, bLow, pal.edge, pal.shadow, sel ? 2.2f : 1.5f);
            if (app.welcomeFocusIdx == 4 + mi) {
                dl->AddRect(ImVec2(pos.x - Sx(2.0f), pos.y - Sx(2.0f)), ImVec2(pos.x + halfW + Sx(2.0f), pos.y + mBtnH + Sx(2.0f)),
                            ImGui::ColorConvertFloat4ToU32(pal.ink), Sx(9.0f), 0, Sx(2.0f));
            }
            ImU32 tCol = ImGui::ColorConvertFloat4ToU32(sel ? acc.textOnAccent : pal.ink);
            DrawDeviceIcon(dl, ImVec2(pos.x + Sx(24.0f), pos.y + mBtnH * 0.5f), Sx(22.0f), isMob, tCol);
            const char* lbl = isMob ? "Mobile" : "Desktop";
            ImVec2 ts = fBold->CalcTextSizeA(Sx(15.5f), FLT_MAX, 0.0f, lbl);
            dl->AddText(fBold, Sx(15.5f), ImVec2(pos.x + Sx(46.0f), pos.y + (mBtnH - ts.y) * 0.5f), tCol, lbl);
            ImGui::PopID();
        }
        ImGui::EndGroup();

        ImGui::SameLine(0.0f, colGap);
        ImGui::BeginGroup();
        ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, startY));
        ImGui::TextColored(pal.muted, "%s", Tr(L, "Ativar o Adblock?", "Enable AdBlock?", "¿Activar AdBlock?",
                                               "Включить AdBlock?", "Activer AdBlock ?", "AdBlock aktivieren?"));
        if (DrawGlassButton(app, Tr(L, "Ativar##w_abon", "Enable##w_abon", "Activar##w_abon", "Включить##w_abon", "Activer##w_abon", "Aktivieren##w_abon"),
                            ImVec2(halfW, mBtnH), app.adBlockEnabled ? BtnStyle::Primary : BtnStyle::Secondary)) {
            app.adBlockEnabled = true;
            app.saveSettings();
        }
        if (DrawGlassButton(app, Tr(L, "Desativar##w_aboff", "Disable##w_aboff", "Desactivar##w_aboff", "Выключить##w_aboff", "Désactiver##w_aboff", "Aus##w_aboff"),
                            ImVec2(halfW, mBtnH), !app.adBlockEnabled ? BtnStyle::Primary : BtnStyle::Secondary)) {
            app.adBlockEnabled = false;
            app.saveSettings();
        }
        ImGui::EndGroup();

        ImGui::TextColored(pal.muted, "%s", Tr(L, "Favoritos podem ter modo, Leitura e JS individuais.",
                                               "Bookmarks support individual mode, Reader & JS.",
                                               "Los marcadores tienen modo, Lectura y JS propios.",
                                               "Для каждой закладки можно задать режим, Чтение и JS.",
                                               "Chaque favori a ses propres options Mode, Lecture et JS.",
                                               "Lesezeichen haben eigene Modus-, Lese- & JS-Optionen."));
    } else {
        // Step 5/5: Shortcuts ("Apagar tela", never "Modo Cinema")
        auto drawShortcutRow = [&](const char* keyBadge, const char* desc) {
            ImVec2 p = ImGui::GetCursorScreenPos();
            float rh = Sx(38.0f);
            DrawBananaBox(dl, p, ImVec2(p.x + fullW, p.y + rh), Sx(8.0f),
                          pal.panelBand, pal.panelBody, pal.panelLow, pal.edge, pal.shadow, 1.5f);
            float kw = Sx(118.0f);
            DrawBananaBox(dl, ImVec2(p.x + Sx(6.0f), p.y + Sx(5.0f)), ImVec2(p.x + Sx(6.0f) + kw, p.y + rh - Sx(5.0f)),
                          Sx(6.0f), MixColor(acc.color, ImVec4(1,1,1,1), 0.22f), acc.color, MixColor(acc.color, ImVec4(0,0,0,1), 0.28f),
                          pal.edge, ImVec4(0,0,0,0), 1.3f);
            ImVec2 ks = fBold->CalcTextSizeA(Sx(13.5f), FLT_MAX, 0.0f, keyBadge);
            dl->AddText(fBold, Sx(13.5f), ImVec2(p.x + Sx(6.0f) + (kw - ks.x) * 0.5f, p.y + (rh - ks.y) * 0.5f),
                        ImGui::ColorConvertFloat4ToU32(acc.textOnAccent), keyBadge);
            ImVec2 ds = fReg->CalcTextSizeA(Sx(14.0f), FLT_MAX, 0.0f, desc);
            dl->AddText(fReg, Sx(14.0f), ImVec2(p.x + kw + Sx(16.0f), p.y + (rh - ds.y) * 0.5f),
                        ImGui::ColorConvertFloat4ToU32(pal.ink), desc);
            ImGui::Dummy(ImVec2(fullW, rh + Sx(3.0f)));
        };
        drawShortcutRow("L2", Tr(L, "Apagar tela do teclado", "Turn off keyboard screen", "Apagar pantalla del teclado",
                                 "Выкл. экран клавиатуры", "Éteindre l'écran clavier", "Tastatur-Bildschirm aus"));
        drawShortcutRow("L1 / R1", Tr(L, "Trocar de aba", "Switch tabs", "Cambiar pestañas", "Смена вкладок", "Changer d'onglet", "Tabs wechseln"));
        drawShortcutRow("L1 + R1", Tr(L, "Trocar telas (Web cima/baixo)", "Swap screens (Web top/bottom)", "Invertir pantallas (Web arriba/abajo)", "Поменять экраны (Веб верх/низ)", "Inverser les écrans (Web haut/bas)", "Bildschirme tauschen (Web oben/unten)"));
        drawShortcutRow("R2", Tr(L, "Proporção do vídeo", "Video aspect ratio", "Proporción de vídeo", "Формат видео", "Format vidéo", "Videoformat"));
        drawShortcutRow("START", Tr(L, "Abrir Configurações", "Open Settings", "Abrir Ajustes", "Настройки", "Paramètres", "Einstellungen"));
        drawShortcutRow("Trackpad", Tr(L, "Mover cursor na tela superior", "Move top screen cursor", "Mover cursor arriba",
                                       "Курсор на верхнем экране", "Curseur écran supérieur", "Cursor oben bewegen"));
        drawShortcutRow(Tr(L, "Leitura", "Reader", "Lectura", "Чтение", "Lecture", "Lesen"),
                        Tr(L, "Limpar artigos longos", "Clean long articles", "Limpiar artículos", "Очистка статей", "Épurer les articles", "Artikel bereinigen"));
    }

    ImGui::EndChild();

    // Footer ALWAYS starts on a clean new line below WelcomeBody (never overlaps!)
    const float navW = Sx(148.0f);
    if (DrawBananaHintChip(app, "##w_prev", "B",
                           Tr(L, "Voltar", "Back", "Atrás", "Назад", "Retour", "Zurück"),
                           footerH, false)) {
        if (app.welcomeStep > 0) {
            app.welcomeStep--;
            app.welcomeStepStartMs = SDL_GetTicks();
            app.markBottomDirty(3);
        }
    }
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + Sx(8.0f), ImGui::GetWindowContentRegionMax().x - navW));
    if (app.welcomeStep < 5) {
        if (DrawBananaHintChip(app, "##w_next", "A",
                               Tr(L, "Próximo", "Next", "Siguiente", "Далее", "Suivant", "Weiter"),
                               footerH, true)) {
            app.welcomeStep++;
            app.welcomeStepStartMs = SDL_GetTicks();
            app.markBottomDirty(3);
        }
    } else {
        if (DrawBananaHintChip(app, "##w_done", "A",
                               Tr(L, "Começar!", "Start!", "¡Empezar!", "Начать!", "C'est parti !", "Los geht's!"),
                               footerH, true)) {
            FinishWelcomeOnboarding(app);
        }
    }
}

void DrawBottomScreen(AppState& app) {
    if (app.cinemaMode) return; // Skip bottom UI work completely while bottom screen is off!

    const ActiveAccent acc = GetActiveAccent(app);
    const BananaPalette pal = GetEffectivePalette(app);
    const bool dark = app.isDarkUi();

    ImVec2 winMin(g_dualWindows ? 0.0f : static_cast<float>(g_panelW), 0.0f);
    ImVec2 winSize(static_cast<float>(g_panelW), static_cast<float>(g_panelH));
    ImGui::SetNextWindowPos(winMin);
    ImGui::SetNextWindowSize(winSize);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Sx(12.0f), Sx(10.0f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Sx(6.0f), Sx(5.0f)));

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground;
    ImGui::Begin("BottomScreen", nullptr, flags);

    ImDrawList* winDl = ImGui::GetWindowDrawList();
    DrawBananaScreenBackdrop(winDl, winMin, winSize, pal);

    WebTab* tab = app.currentTab();

    // Optional compact Microphone Permission banner (shown when a site calls getUserMedia for audio)
    if (app.pendingPermReq) {
        const float permH = Sx(34.0f);
        const float actW = Sx(82.0f);
        const float availPermW = ImGui::GetContentRegionAvail().x;
        const float textW = std::max(Sx(120.0f), availPermW - actW * 2.0f - Sx(12.0f));
        ImVec2 p = ImGui::GetCursorScreenPos();
        DrawBananaBox(winDl, p, ImVec2(p.x + textW, p.y + permH), Sx(8.0f),
                      pal.panelBand, pal.panelBody, pal.panelLow, acc.color, pal.shadow, 2.0f);
        char pMsg[128];
        std::snprintf(
            pMsg, sizeof(pMsg),
            Tr(app.lang, "Microfone: %s?", "Microphone: %s?", "Micrófono: %s?", "Микрофон: %s?", "Micro : %s ?", "Mikrofon: %s?"),
            TruncateUtf8(app.pendingPermOrigin, 22).c_str()
        );
        ImVec2 ts = ImGui::CalcTextSize(pMsg);
        winDl->PushClipRect(ImVec2(p.x + Sx(6.0f), p.y), ImVec2(p.x + textW - Sx(6.0f), p.y + permH), true);
        winDl->AddText(ImVec2(p.x + Sx(10.0f), p.y + (permH - ts.y) * 0.5f),
                       ImGui::ColorConvertFloat4ToU32(pal.ink), pMsg);
        winDl->PopClipRect();
        ImGui::Dummy(ImVec2(textW, permH));
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (DrawGlassButton(app, Tr(app.lang, "Permitir##perm_ok", "Allow##perm_ok", "Permitir##perm_ok", "Разреш.##perm_ok", "Autoriser##perm_ok", "Erlauben##perm_ok"),
                            ImVec2(actW, permH), BtnStyle::Primary)) {
            app.resolvePermissionRequest(true);
        }
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (DrawGlassButton(app, Tr(app.lang, "Negar##perm_no", "Deny##perm_no", "Denegar##perm_no", "Запрет.##perm_no", "Refuser##perm_no", "Ablehnen##perm_no"),
                            ImVec2(actW, permH), BtnStyle::Secondary)) {
            app.resolvePermissionRequest(false);
        }
    }

    if (app.showWelcome && !app.editingProfileName) {
        DrawWelcomeBottom(app);
    } else if (app.showWhatsNew) {
        DrawWhatsNewBottom(app);
    } else if (app.mode == DeckMode::Keyboard) {
        // Row 1: [◀] [▶] [↻] [ Compact URL Bar ] [✕] [★] [⚙] [Battery • Clock]
        const float navH = Sx(35.0f);
        const float btnW = Sx(30.0f);
        const float clearW = Sx(28.0f);
        const float statusPillW = (app.battery.percent >= 0) ? Sx(118.0f) : Sx(58.0f);

        if (DrawGlassButton(app, "◀", ImVec2(btnW, navH)) && tab->webView && webkit_web_view_can_go_back(tab->webView)) {
            webkit_web_view_go_back(tab->webView);
        }
        ImGui::SameLine(0.0f, Sx(4.0f));
        if (DrawGlassButton(app, "▶", ImVec2(btnW, navH)) && tab->webView && webkit_web_view_can_go_forward(tab->webView)) {
            webkit_web_view_go_forward(tab->webView);
        }
        ImGui::SameLine(0.0f, Sx(4.0f));
        if (DrawGlassButton(app, "↻", ImVec2(btnW, navH)) && tab->webView && !tab->url.empty()) {
            if (tab->state == TabLifecycleState::ERROR) app.reloadErrorTab(tab);
            else webkit_web_view_reload(tab->webView);
        }
        ImGui::SameLine(0.0f, Sx(5.0f));

        const float urlW = std::max(Sx(110.0f), ImGui::GetContentRegionAvail().x - clearW - statusPillW - Sx(9.0f));
        const bool urlFocused = (!app.typeToPage && !app.editingProfileName);

        {
            ImVec2 uMin = ImGui::GetCursorScreenPos();
            ImVec2 uMax(uMin.x + urlW, uMin.y + navH);

            if (urlFocused) {
                winDl->AddRect(
                    ImVec2(uMin.x - Sx(1.5f), uMin.y - Sx(1.5f)),
                    ImVec2(uMax.x + Sx(1.5f), uMax.y + Sx(1.5f)),
                    ImGui::ColorConvertFloat4ToU32(acc.color), Sx(9.5f), 0, Sx(2.0f)
                );
            }
            DrawBananaBox(winDl, uMin, uMax, Sx(8.0f), pal.panelBand, pal.panelBody, pal.panelLow,
                          urlFocused ? acc.color : pal.edge, pal.shadow, 2.0f);

            if (tab->loading && tab->loadProgress > 0.01 && tab->loadProgress < 0.995) {
                float progW = (urlW - Sx(8.0f)) * static_cast<float>(std::clamp(tab->loadProgress, 0.06, 1.0));
                winDl->AddRectFilled(
                    ImVec2(uMin.x + Sx(4.0f), uMax.y - Sx(4.0f)),
                    ImVec2(uMin.x + Sx(4.0f) + progW, uMax.y - Sx(2.0f)),
                    ImGui::ColorConvertFloat4ToU32(acc.color), Sx(1.5f)
                );
            }

            if (ImGui::InvisibleButton("##url_bar_tap", ImVec2(urlW, navH))) {
                app.editingProfileName = false;
                if (app.typeToPage || app.trackpadMode) {
                    app.typeToPage = false;
                    app.trackpadMode = false;
                } else {
                    app.typeToPage = true;
                }
                app.markBottomDirty(3);
            }

            float curX = uMin.x + Sx(8.0f);
            if (urlFocused) {
                bool blinkOn = ((SDL_GetTicks() / 520) % 2) == 0;
                ImU32 blockCol = ImGui::ColorConvertFloat4ToU32(blinkOn ? acc.color : MixColor(acc.color, pal.panelBody, 0.55f));
                winDl->AddRectFilled(
                    ImVec2(curX, uMin.y + Sx(7.0f)),
                    ImVec2(curX + Sx(5.0f), uMax.y - Sx(7.0f)),
                    blockCol, Sx(1.0f)
                );
                curX += Sx(9.0f);
            }

            std::string urlDisp = (app.urlBuf[0] != '\0')
                                      ? std::string(app.urlBuf)
                                      : std::string(Tr(app.lang,
                                                       "Digite URL ou pesquisa...",
                                                       "Type URL or search...",
                                                       "Escribe URL o búsqueda...",
                                                       "Введите URL или запрос...",
                                                       "Entrez une URL ou recherche...",
                                                       "URL oder Suche eingeben..."));
            bool isPh = (app.urlBuf[0] == '\0');
            ImFont* fR = app.fontRegular ? app.fontRegular : ImGui::GetFont();
            float fSz = Sx(15.5f);
            ImVec2 ts = fR->CalcTextSizeA(fSz, FLT_MAX, 0.0f, urlDisp.c_str());
            float maxVisW = (uMax.x - Sx(8.0f)) - curX;
            float drawX = curX;
            if (!isPh && urlFocused && ts.x > maxVisW) {
                drawX = (uMax.x - Sx(8.0f)) - ts.x;
            }
            winDl->PushClipRect(ImVec2(curX, uMin.y + Sx(2.0f)), ImVec2(uMax.x - Sx(6.0f), uMax.y - Sx(2.0f)), true);
            winDl->AddText(fR, fSz, ImVec2(drawX, uMin.y + (navH - ts.y) * 0.5f - Sx(0.5f)),
                           ImGui::ColorConvertFloat4ToU32(isPh ? pal.muted : pal.ink), urlDisp.c_str());
            winDl->PopClipRect();
        }

        ImGui::SameLine(0.0f, Sx(4.0f));
        if (DrawGlassButton(app, "✕##clear_url", ImVec2(clearW, navH))) {
            app.urlBuf[0] = '\0';
            app.editingProfileName = false;
            app.trackpadMode = false;
            app.typeToPage = false;
            app.markBottomDirty(3);
        }

        // BananaOS Beveled Status Pill (Battery Icon + % + Clock)
        ImGui::SameLine(0.0f, Sx(5.0f));
        {
            ImVec2 p = ImGui::GetCursorScreenPos();
            DrawBananaBox(winDl, p, ImVec2(p.x + statusPillW, p.y + navH), Sx(8.0f),
                          pal.panelBand, pal.panelBody, pal.panelLow, pal.edge, pal.shadow, 2.0f);

            ImU32 txtCol = ImGui::ColorConvertFloat4ToU32(pal.ink);
            float curX = p.x + Sx(7.0f);
            if (app.battery.percent >= 0) {
                float batW = Sx(18.0f), batH = Sx(10.5f);
                DrawBatteryIcon(winDl, ImVec2(curX, p.y + (navH - batH) * 0.5f),
                                batW, batH, app.battery.percent, app.battery.charging, dark);
                curX += batW + Sx(4.0f);

                char pctBuf[16];
                std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", app.battery.percent);
                ImVec2 pctSz = ImGui::CalcTextSize(pctBuf);
                winDl->AddText(ImVec2(curX, p.y + (navH - pctSz.y) * 0.5f - Sx(0.5f)), txtCol, pctBuf);
                curX += pctSz.x + Sx(5.0f);

                winDl->AddCircleFilled(ImVec2(curX, p.y + navH * 0.5f), Sx(1.4f),
                                       ImGui::ColorConvertFloat4ToU32(pal.muted));
                curX += Sx(4.5f);
            }

            ImVec2 clkSz = ImGui::CalcTextSize(app.clockStr.c_str());
            float clkX = (app.battery.percent >= 0) ? curX : (p.x + (statusPillW - clkSz.x) * 0.5f);
            winDl->AddText(ImVec2(clkX, p.y + (navH - clkSz.y) * 0.5f - Sx(0.5f)), txtCol, app.clockStr.c_str());

            ImGui::Dummy(ImVec2(statusPillW, navH));
        }

        // Row 2: Tabs Strip below the URL bar
        if (!app.editingProfileName) {
            const float tabH = Sx(34.0f);
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
            ImGui::BeginChild("TabsBar", ImVec2(0, tabH + Sx(2.0f)), false,
                              ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            HandleTouchDragScroll(app, false, true);
            for (int i = 0; i < static_cast<int>(app.tabs.size()); ++i) {
                if (i > 0) ImGui::SameLine(0.0f, Sx(5.0f));
                bool active = (i == app.activeTabIdx);

                ImGui::PushID(app.tabs[i]->id);
                ImVec2 pos = ImGui::GetCursorScreenPos();
                float tabW = Sx(146.0f);

                if (ImGui::InvisibleButton("##tab_btn", ImVec2(tabW, tabH))) {
                    app.switchTabTo(i);
                }

                ImDrawList* dl = ImGui::GetWindowDrawList();
                ImVec4 tBody = active ? acc.color : pal.panelBody;
                ImVec4 tBand = active ? MixColor(acc.color, ImVec4(1, 1, 1, 1), 0.24f) : pal.panelBand;
                ImVec4 tLow  = active ? MixColor(acc.color, ImVec4(0, 0, 0, 1), 0.30f) : pal.panelLow;
                DrawBananaBox(dl, pos, ImVec2(pos.x + tabW, pos.y + tabH), Sx(8.0f),
                              tBand, tBody, tLow, pal.edge, pal.shadow, 2.0f);

                DrawFaviconAt(app, dl, app.tabs[i]->url,
                              ImVec2(pos.x + Sx(7.0f), pos.y + (tabH - Sx(18.0f)) * 0.5f), Sx(18.0f));
                std::string rawLbl = app.tabs[i]->is_hibernated ? ("☾ " + app.tabs[i]->title) : app.tabs[i]->title;
                std::string lbl = TruncateUtf8(rawLbl, 12);
                ImVec2 ts = ImGui::CalcTextSize(lbl.c_str());
                ImU32 tabTxtCol = ImGui::ColorConvertFloat4ToU32(active ? acc.textOnAccent : pal.ink);
                dl->AddText(ImVec2(pos.x + Sx(30.0f), pos.y + (tabH - ts.y) * 0.5f - Sx(0.5f)), tabTxtCol, lbl.c_str());

                if (app.tabs.size() > 1) {
                    ImGui::SameLine(0.0f, Sx(2.0f));
                    if (DrawGlassButton(app, "✕##close_tab", ImVec2(Sx(26.0f), tabH))) {
                        app.closeTab(i);
                        ImGui::PopID();
                        break;
                    }
                }
                ImGui::PopID();
            }
            ImGui::SameLine(0.0f, Sx(5.0f));
            if (DrawGlassButton(app, "+##new_tab", ImVec2(Sx(34.0f), tabH))) {
                app.newTab();
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();

            // Row 3: [ Library ] [ Trackpad / Keyboard ]   [ CPU GPU RAM(MB) SD ]  [⚙]
            const auto& str = S(app.lang);
            const float utilH = Sx(33.0f);
            const float availRow3 = ImGui::GetContentRegionAvail().x;
            const float row3MaxX = ImGui::GetCursorPosX() + availRow3;
            const float gearW = Sx(34.0f);

            char perfLine[64] = "";
            float pillW = 0.0f;
            ImFont* fP = app.fontRegular ? app.fontRegular : ImGui::GetFont();
            const float pSz = Sx(14.5f);
            ImVec2 pts(0.0f, 0.0f);
            if (app.showPerfMonitor) {
                std::snprintf(perfLine, sizeof(perfLine), "CPU %d%% • %dM",
                              app.perf.cpuPct, app.perf.ramUsedMb);
                pts = fP->CalcTextSizeA(pSz, FLT_MAX, 0.0f, perfLine);
                float minPillW = fP->CalcTextSizeA(pSz, FLT_MAX, 0.0f, "CPU 100% • 999M").x + Sx(12.0f);
                pillW = std::max(pts.x + Sx(12.0f), minPillW);
            }

            const float rightReserve = gearW + (app.showPerfMonitor ? (pillW + Sx(10.0f)) : Sx(6.0f));
            const float leftTotalW = std::max(Sx(240.0f), availRow3 - rightReserve - Sx(8.0f)); // 2 gaps of 4px
            const float btn3W = std::floor(leftTotalW / 3.0f);
            const float libW = btn3W;
            const float tpBtnW = btn3W;
            const float rdrBtnW = leftTotalW - libW - tpBtnW;

            if (DrawGlassButton(app, str.tabLibrary, ImVec2(libW, utilH), BtnStyle::Secondary)) {
                app.mode = DeckMode::Library;
                app.libRowIdx = 0;
            }
            ImGui::SameLine(0.0f, Sx(4.0f));
            const char* tpToggleLbl = app.trackpadMode
                                          ? str.tabKeyboard
                                          : Tr(app.lang, "Trackpad", "Trackpad", "Trackpad", "Трекпад", "Trackpad", "Trackpad");
            if (DrawGlassButton(app, tpToggleLbl, ImVec2(tpBtnW, utilH),
                                app.trackpadMode ? BtnStyle::Primary : BtnStyle::Secondary)) {
                app.trackpadMode = !app.trackpadMode;
                if (app.trackpadMode) {
                    app.typeToPage = true;
                    if (!app.cursorInitialized) {
                        app.cursorX = g_panelW * 0.5f;
                        app.cursorY = g_panelH * 0.5f;
                        app.cursorInitialized = true;
                    }
                    app.cursorVisible = true;
                    app.cursorLastMoveMs = SDL_GetTicks();
                }
                app.markBottomDirty(3);
            }
            ImGui::SameLine(0.0f, Sx(4.0f));
            const char* rdrLbl = Tr(app.lang, "Leitura##rdr", "Reader##rdr", "Lectura##rdr", "Чтение##rdr", "Lecture##rdr", "Lesen##rdr");
            if (DrawGlassButton(app, rdrLbl, ImVec2(rdrBtnW, utilH),
                                tab->readerModeActive ? BtnStyle::Primary : BtnStyle::Secondary)) {
                app.toggleReaderMode();
            }

            if (app.showPerfMonitor) {
                float maxPerfRight = row3MaxX - gearW - Sx(6.0f);
                ImGui::SameLine(maxPerfRight - pillW);
                ImVec2 pp = ImGui::GetCursorScreenPos();
                DrawBananaBox(winDl, pp, ImVec2(pp.x + pillW, pp.y + utilH), Sx(8.0f),
                              pal.panelBand, pal.panelBody, pal.panelLow, pal.edge, pal.shadow, 1.8f);
                winDl->AddText(fP, pSz, ImVec2(pp.x + (pillW - pts.x) * 0.5f, pp.y + (utilH - pts.y) * 0.5f - Sx(0.5f)),
                               ImGui::ColorConvertFloat4ToU32(pal.ink), perfLine);
                ImGui::Dummy(ImVec2(pillW, utilH));
            }

            ImGui::SameLine(std::max(ImGui::GetCursorPosX() + Sx(6.0f), row3MaxX - gearW));
            {
                ImVec2 gPos = ImGui::GetCursorScreenPos();
                if (DrawGlassButton(app, "##settings_btn", ImVec2(gearW, utilH))) {
                    app.mode = DeckMode::Settings;
                    app.settingsInCategory = false;
                }
                DrawGearIcon(winDl, ImVec2(gPos.x + gearW * 0.5f, gPos.y + utilH * 0.5f),
                             Sx(8.2f), ImGui::ColorConvertFloat4ToU32(pal.ink));
            }
        }

        if (app.trackpadMode && !app.editingProfileName) {
            DrawTrackpad(app);
        } else {
            DrawKeyboard(app);
        }
    } else if (app.mode == DeckMode::Library) {
        DrawLibrary(app);
    } else {
        DrawSettings(app);
    }

    ImGui::End();
    ImGui::PopStyleVar(2);
}

void LoadFonts(AppState& app) {
    ImGuiIO& io = ImGui::GetIO();
    static ImVector<ImWchar> ranges;
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(io.Fonts->GetGlyphRangesDefault());
    builder.AddRanges(io.Fonts->GetGlyphRangesCyrillic());
    static const ImWchar kLatinExt[] = { 0x00A0, 0x00FF, 0 };
    builder.AddRanges(kLatinExt);
    builder.AddText("◀▶▲▼↻★⚙✕⌫⇧−+•…☾↓◈◎◆▣—≤≥¿¡№");
    builder.BuildRanges(&ranges);

    auto firstExisting = [](std::initializer_list<const char*> paths) -> const char* {
        for (const char* p : paths) {
            if (p && fs::exists(p)) return p;
        }
        return nullptr;
    };

    const char* uiReg  = firstExisting({"./fonts/ntlg.ttf", "/data/banana/themes/3ds-home-menu/fonts/ntlg.ttf",
                                        "/usr/share/banana/banana/fonts/Inter-Regular.ttf"});
    const char* uiBold = firstExisting({"./fonts/ntlg.ttf", "/data/banana/themes/3ds-home-menu/fonts/ntlg.ttf",
                                        "/usr/share/banana/banana/fonts/Inter-SemiBold.ttf",
                                        "/usr/share/banana/banana/fonts/Inter-Bold.ttf"});
    const char* dvReg   = firstExisting({"./fonts/DejaVuSans.ttf"});
    const char* dvBold  = firstExisting({"./fonts/DejaVuSans-Bold.ttf", "./fonts/DejaVuSans.ttf"});

    auto loadWithFallback = [&](const char* primary, const char* fallback, float primaryPx, float fallbackPx) -> ImFont* {
        ImFontConfig pcfg;
        pcfg.OversampleH = 2;
        pcfg.OversampleV = 1;
        pcfg.PixelSnapH = true;
        if (primary) {
            ImFont* f = io.Fonts->AddFontFromFileTTF(primary, Sx(primaryPx), &pcfg, ranges.Data);
            if (f && fallback) {
                ImFontConfig mcfg;
                mcfg.MergeMode = true;
                mcfg.OversampleH = 2;
                mcfg.OversampleV = 1;
                mcfg.PixelSnapH = true;
                io.Fonts->AddFontFromFileTTF(fallback, Sx(fallbackPx), &mcfg, ranges.Data);
            }
            if (f) return f;
        }
        if (fallback) {
            return io.Fonts->AddFontFromFileTTF(fallback, Sx(fallbackPx), &pcfg, ranges.Data);
        }
        return nullptr;
    };

    app.fontRegular = loadWithFallback(uiReg, dvReg, 18.0f, 17.0f);
    app.fontBold    = loadWithFallback(uiBold ? uiBold : uiReg, dvBold, 19.5f, 18.5f);
    app.fontKeys    = loadWithFallback(uiBold ? uiBold : uiReg, dvBold, 25.0f, 23.5f);

    if (!app.fontRegular) {
        app.fontRegular = io.Fonts->AddFontDefault();
        app.fontBold    = app.fontRegular;
        app.fontKeys    = app.fontRegular;
    } else {
        if (!app.fontBold) app.fontBold = app.fontRegular;
        if (!app.fontKeys) app.fontKeys = app.fontBold;
        io.FontDefault = app.fontRegular;
    }
}

} // namespace

int main(int argc, char** argv) {
    InstallCrashHandler();
    bool headlessTest = false;
    bool safeModeArg = false;
    std::string captureDir;
    std::vector<const char*> posArgs;
    for (int ai = 1; ai < argc; ++ai) {
        if (std::strcmp(argv[ai], "--headless-test") == 0) headlessTest = true;
        else if (std::strcmp(argv[ai], "--safe-mode") == 0) safeModeArg = true;
        else if (std::strcmp(argv[ai], "--capture-shots") == 0 && ai + 1 < argc) captureDir = argv[++ai];
        else if (argv[ai][0] != '\0' && argv[ai][0] != '-') posArgs.push_back(argv[ai]);
    }
    if (headlessTest) {
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        std::setvbuf(stderr, nullptr, _IONBF, 0);
    }
    if (safeModeArg) {
        setenv("BANANA_FORCE_SW", "1", 1);
    }
    std::fprintf(stderr, "[banana] BananaBrowser %s starting%s...\n",
                 kAppVersion, safeModeArg ? " (--safe-mode)" : "");

    AppState app;
    app.safeMode = safeModeArg;
    app.dataDir = "./userdata";
    app.favDir = "./userdata/favicons";
    app.downloadDir = fs::exists("/data") ? "/data/Downloads" : "./userdata/downloads";
    // Load settings BEFORE configuring WebKit memory/env profile so Debug flags (dbg_force_1gb, dbg_no_cjit, etc.) apply on boot!
    app.totalRamMb = GetTotalRamMb();
    app.loadSettings();
    if (app.safeMode) {
        app.showWelcome = false;
        app.showWhatsNew = false;
        std::fprintf(stderr, "[safe-mode] Safe Mode ACTIVE (SHM software rendering, startup overlays skipped, WebProcess recycle disabled).\n");
    }
    app.configureWebKitMemoryPressure();

    wpe_loader_init("libWPEBackend-fdo-1.0.so.1");

    // Stage SQLite cookies in RAM (/tmp/banana-live-data); on 1GB profile keep heavy webdata on disk so tmpfs doesn't eat RAM!
    const char* liveDataEnv = (!headlessTest) ? std::getenv("BANANA_LIVE_DATA_DIR") : nullptr;
    if (liveDataEnv && liveDataEnv[0] != '\0') {
        app.liveDataDir = liveDataEnv;
    }
    std::string storageBaseDir = app.liveDataDir.empty() ? app.dataDir : app.liveDataDir;
    std::string webDataDir = (app.isProfile1Gb() ? app.dataDir : storageBaseDir) + "/webdata";
    std::string cookiesDbPath = storageBaseDir + "/cookies.sqlite";
    const char* xdgCacheEnv = (!headlessTest) ? std::getenv("XDG_CACHE_HOME") : nullptr;
    std::string webCacheDir = std::string((xdgCacheEnv && xdgCacheEnv[0]) ? xdgCacheEnv : (app.dataDir + "/cache")) + "/webcache";
    fs::create_directories(webDataDir);
    fs::create_directories(webCacheDir);
    if (!headlessTest) {
        if (!app.liveDataDir.empty()) {
            std::error_code ec;
            fs::remove_all(app.dataDir + "/webcache", ec);
        }
        app.cpuBoost.init();
        app.cpuBoost.applyMode(app.dbgPowerMode, 0);
    }

    auto initWebContext = [&]() {
        app.configureWebKitMemoryPressure();

        app.networkSession = webkit_network_session_new(webDataDir.c_str(), webCacheDir.c_str());
        WebKitMemoryPressureSettings* netMps = app.createMemoryPressureSettings();
        webkit_network_session_set_memory_pressure_settings(netMps);
        webkit_memory_pressure_settings_free(netMps);
        webkit_network_session_set_itp_enabled(app.networkSession, FALSE);
        webkit_network_session_set_persistent_credential_storage_enabled(app.networkSession, TRUE);
        app.dataManager = webkit_network_session_get_website_data_manager(app.networkSession);
        WebKitCookieManager* cm = webkit_network_session_get_cookie_manager(app.networkSession);
        if (cm) {
            webkit_cookie_manager_set_persistent_storage(
                cm,
                cookiesDbPath.c_str(),
                WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE
            );
            webkit_cookie_manager_set_accept_policy(cm, WEBKIT_COOKIE_POLICY_ACCEPT_ALWAYS);
        }
        g_signal_connect(app.networkSession, "download-started", G_CALLBACK(OnDownloadStarted), &app);

        WebKitMemoryPressureSettings* ctxMps = app.createMemoryPressureSettings();
        app.webContext = WEBKIT_WEB_CONTEXT(g_object_new(
            WEBKIT_TYPE_WEB_CONTEXT,
            "memory-pressure-settings", ctxMps,
            nullptr
        ));
        webkit_memory_pressure_settings_free(ctxMps);
        app.applyCacheModel();
        app.applyWebContextLang();

        app.contentManager = webkit_user_content_manager_new();
        static const char* kYtAllowList[] = {
            "https://*.youtube.com/*", "https://youtube.com/*",
            "https://*.youtu.be/*", "https://youtu.be/*", nullptr
        };
        static const char* kGoogleYtAllowList[] = {
            "https://*.google.com/*", "https://google.com/*",
            "https://*.youtube.com/*", "https://youtube.com/*", nullptr
        };
        app.baseUxStyle = webkit_user_style_sheet_new(
            kBaseUxCss, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_STYLE_LEVEL_USER, nullptr, nullptr
        );
        app.globalPerfStyle = webkit_user_style_sheet_new(
            kGlobalAnimDisableCss, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
            WEBKIT_USER_STYLE_LEVEL_USER, nullptr, nullptr
        );
        app.baseUxScript = webkit_user_script_new(
            kBaseUxJs, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END, nullptr, nullptr
        );
        app.liteModeStyle = webkit_user_style_sheet_new(
            kLiteModeCss, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_STYLE_LEVEL_USER, nullptr, nullptr
        );
        std::string imgOptJs = BuildImageOptJs(app.isProfile1Gb() ? 320 : 400);
        app.imageOptScript = webkit_user_script_new(
            imgOptJs.c_str(), WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END, nullptr, nullptr
        );
        app.avatarScript = webkit_user_script_new(
            kAvatarGrabJs, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END, kGoogleYtAllowList, nullptr
        );
        webkit_user_content_manager_register_script_message_handler(app.contentManager, "bananaAvatar", nullptr);
        g_signal_connect(
            app.contentManager, "script-message-received::bananaAvatar",
            G_CALLBACK(+[](WebKitUserContentManager*, JSCValue* val, gpointer ud) {
                auto* a = static_cast<AppState*>(ud);
                if (!val || !jsc_value_is_string(val)) return;
                gchar* s = jsc_value_to_string(val);
                if (s) {
                    std::string url(s);
                    g_free(s);
                    if (url.rfind("https://", 0) == 0 &&
                        (url.find("googleusercontent.com") != std::string::npos ||
                         url.find("yt3.ggpht.com") != std::string::npos)) {
                        std::fprintf(stderr, "[avatar] Detected Google/YouTube profile photo: %s\n", url.c_str());
                        a->fetchAvatarFromUrl(url);
                    }
                }
            }),
            &app
        );
        webkit_user_content_manager_register_script_message_handler(app.contentManager, "bananaFs", nullptr);
        g_signal_connect(
            app.contentManager, "script-message-received::bananaFs",
            G_CALLBACK(+[](WebKitUserContentManager*, JSCValue* val, gpointer ud) {
                auto* a = static_cast<AppState*>(ud);
                if (!val || !jsc_value_is_string(val)) return;
                gchar* s = jsc_value_to_string(val);
                if (s) {
                    a->isFullscreen = (s[0] == '1');
                    a->markBottomDirty(2);
                    g_free(s);
                }
            }),
            &app
        );
        webkit_user_content_manager_register_script_message_handler(app.contentManager, "bananaInputFocus", nullptr);
        g_signal_connect(
            app.contentManager, "script-message-received::bananaInputFocus",
            G_CALLBACK(+[](WebKitUserContentManager*, JSCValue* val, gpointer ud) {
                auto* a = static_cast<AppState*>(ud);
                if (!val || !jsc_value_is_string(val)) return;
                gchar* s = jsc_value_to_string(val);
                if (s) {
                    bool focused = (s[0] == '1');
                    g_free(s);
                    if (focused) {
                        if (a->mode == DeckMode::Keyboard && a->trackpadMode && !a->editingProfileName) {
                            a->trackpadMode = false;
                            a->trackpadAutoReturn = true;
                            a->typeToPage = true;
                            a->markBottomDirty(3);
                        }
                    } else {
                        if (a->trackpadAutoReturn && a->mode == DeckMode::Keyboard && !a->editingProfileName) {
                            a->trackpadMode = true;
                            a->trackpadAutoReturn = false;
                            a->markBottomDirty(3);
                        }
                    }
                }
            }),
            &app
        );
        webkit_user_content_manager_register_script_message_handler(app.contentManager, "bananaThemeColor", nullptr);
        g_signal_connect(
            app.contentManager, "script-message-received::bananaThemeColor",
            G_CALLBACK(+[](WebKitUserContentManager*, JSCValue* val, gpointer ud) {
                auto* a = static_cast<AppState*>(ud);
                if (!val || !jsc_value_is_string(val) || a->tabs.empty()) return;
                gchar* s = jsc_value_to_string(val);
                if (s) {
                    std::string raw(s);
                    g_free(s);
                    ImVec4 parsed{};
                    if (ParseCssColorToVec4(raw, parsed)) {
                        WebTab* cur = a->currentTab();
                        if (cur) {
                            cur->siteColor = parsed;
                            cur->hasSiteColor = true;
                            if (a->adaptiveSiteColor) a->markBottomDirty(3);
                        }
                    }
                }
            }),
            &app
        );
        std::string ytJs480 = BuildYouTubeQualityJs(480);
        std::string ytJs360 = BuildYouTubeQualityJs(360);
        app.ytQualityScript480 = webkit_user_script_new(
            ytJs480.c_str(), WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, kYtAllowList, nullptr
        );
        app.ytQualityScript360 = webkit_user_script_new(
            ytJs360.c_str(), WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, kYtAllowList, nullptr
        );
        static const char* kLowRamMediaLimiterJs = R"JS(
(function() {
  if (window.__bananaLowRamMedia) return;
  window.__bananaLowRamMedia = true;
  function tameMedia(el) {
    if (!el || el.__bTamed) return;
    el.__bTamed = true;
    if (el.paused) el.preload = 'none';
    if (window.__bananaMediaIo) window.__bananaMediaIo.observe(el);
  }
  if (typeof IntersectionObserver !== 'undefined') {
    window.__bananaMediaIo = new IntersectionObserver(function(entries) {
      for (var i = 0; i < entries.length; i++) {
        var e = entries[i];
        if (!e.isIntersecting && e.target && !e.target.paused) {
          try { e.target.pause(); } catch(err) {}
        }
      }
    }, { rootMargin: '120px' });
  }
  function scan() {
    var list = document.querySelectorAll('video,audio');
    for (var i = 0; i < list.length; i++) tameMedia(list[i]);
    var blocks = document.querySelectorAll('article, section');
    for (var b = 0; b < blocks.length && b < 40; b++) {
      if (!blocks[b].__bCvDone && blocks[b].offsetHeight > 420) {
        blocks[b].__bCvDone = true;
        blocks[b].style.contentVisibility = 'auto';
      }
    }
  }
  scan();
  setInterval(scan, 2500);
})();
)JS";
        app.lowRamMediaScript = webkit_user_script_new(
            kLowRamMediaLimiterJs, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END, nullptr, nullptr
        );
        app.adBlockStyle = webkit_user_style_sheet_new(
            kAdBlockCss, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_STYLE_LEVEL_USER, nullptr, nullptr
        );
        app.ytAdCleanScript = webkit_user_script_new(
            kYtAdCleanJs, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, kYtAllowList, nullptr
        );
        app.adBlockScript = webkit_user_script_new(
            kAdBlockJs, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END, kYtAllowList, nullptr
        );
        app.filterStore = webkit_user_content_filter_store_new((app.dataDir + "/filters").c_str());
        struct FilterLoadCtx {
            AppState* app;
            std::string id;
            const char* json;
            bool isAdBlock;
        };
        auto loadOrSaveFilter = [&](const char* id, const char* json, bool isAdBlock) {
            auto* ctx = new FilterLoadCtx{&app, id, json, isAdBlock};
            webkit_user_content_filter_store_load(
                app.filterStore, id, nullptr,
                +[](GObject* src, GAsyncResult* res, gpointer ud) {
                    auto* c = static_cast<FilterLoadCtx*>(ud);
                    GError* err = nullptr;
                    WebKitUserContentFilter* flt = webkit_user_content_filter_store_load_finish(
                        WEBKIT_USER_CONTENT_FILTER_STORE(src), res, &err
                    );
                    if (flt) {
                        if (c->isAdBlock) c->app->adBlockFilter = flt;
                        else c->app->lowRamFilter = flt;
                        c->app->applyAdBlockState();
                        std::fprintf(stderr, "[adblock] Loaded cached filter '%s'\n", c->id.c_str());
                        delete c;
                        return;
                    }
                    if (err) g_error_free(err);
                    GBytes* ruleBytes = g_bytes_new_static(c->json, std::strlen(c->json));
                    webkit_user_content_filter_store_save(
                        WEBKIT_USER_CONTENT_FILTER_STORE(src), c->id.c_str(), ruleBytes, nullptr,
                        +[](GObject* s2, GAsyncResult* r2, gpointer u2) {
                            auto* c2 = static_cast<FilterLoadCtx*>(u2);
                            GError* e2 = nullptr;
                            WebKitUserContentFilter* f2 = webkit_user_content_filter_store_save_finish(
                                WEBKIT_USER_CONTENT_FILTER_STORE(s2), r2, &e2
                            );
                            if (f2) {
                                if (c2->isAdBlock) c2->app->adBlockFilter = f2;
                                else c2->app->lowRamFilter = f2;
                                c2->app->applyAdBlockState();
                                std::fprintf(stderr, "[adblock] Compiled & cached filter '%s'\n", c2->id.c_str());
                            } else if (e2) {
                                std::fprintf(stderr, "[adblock] Filter compile warning (%s): %s\n", c2->id.c_str(), e2->message);
                                g_error_free(e2);
                            }
                            delete c2;
                        },
                        c
                    );
                    g_bytes_unref(ruleBytes);
                },
                ctx
            );
        };
        static const char* kLowRamFilterJson = R"JSON([
            {"trigger":{"url-filter":".*storyboard.*"},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*disqus\\.com.*","load-type":["third-party"]},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*disquscdn\\.com.*","load-type":["third-party"]},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*platform\\.twitter\\.com.*","load-type":["third-party"]},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*connect\\.facebook\\.net.*","load-type":["third-party"]},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*platform\\.instagram\\.com.*","load-type":["third-party"]},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*embed\\.reddit\\.com.*","load-type":["third-party"]},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*maps\\.googleapis\\.com.*","load-type":["third-party"]},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*imasdk\\.googleapis\\.com.*"},"action":{"type":"block"}}
        ])JSON";
        loadOrSaveFilter("banana-adblock-019", kAdBlockRulesJson, true);
        loadOrSaveFilter("banana-lowram-004", kLowRamFilterJson, false);
        app.applyAdBlockState();

        app.soupSession = soup_session_new();
        app.loadAppIcon();
        app.loadLocalAvatar();
        app.loadBookmarks();
        app.loadHistory();
        const bool lowRamBoot = app.isProfile1Gb();
        if (!headlessTest && !lowRamBoot && app.networkSession) {
            for (const auto& bm : app.bookmarks) {
                std::string dom = ExtractDomain(bm.url);
                if (!dom.empty()) {
                    webkit_network_session_prefetch_dns(app.networkSession, dom.c_str());
                    if (dom.find("youtube.com") != std::string::npos) {
                        webkit_network_session_prefetch_dns(app.networkSession, "i.ytimg.com");
                    } else if (dom.find("discord.com") != std::string::npos) {
                        webkit_network_session_prefetch_dns(app.networkSession, "cdn.discordapp.com");
                    }
                }
            }
        }
    };

    if (headlessTest) {
        wpe_fdo_initialize_shm();
        initWebContext();
        const char* testUrl = (!posArgs.empty()) ? posArgs[0] : "https://lite.duckduckgo.com";
        std::fprintf(stderr, "[test] Running headless WPE WebKit %s self-test on %s...\n", kAppVersion, testUrl);
        app.hasGl = false;
        WebTab* t = app.newTab(testUrl);
        // Stress-test all WPE input dispatches BEFORE first frame, with overlays open, and with NaN/extreme deltas
        std::fprintf(stderr, "[test] Running pre-frame & overlay input safety check...\n");
        auto fireAllInputs = [&]() {
            app.dispatchSmoothScroll(0.0, -120.0, 100, 100);
            app.dispatchSmoothScroll(std::numeric_limits<double>::quiet_NaN(), 50.0, -50, 9999);
            DispatchTopCursorMove(app, 320.0f, 240.0f);
            DispatchTopCursorClick(app, true, 1);
            DispatchTopCursorClick(app, false, 1);
            app.dispatchKeySym(0xff0d, 0x0d);
        };
        fireAllInputs();
        app.showWhatsNew = true;  fireAllInputs(); app.showWhatsNew = false;
        app.showWelcome = true;   fireAllInputs(); app.showWelcome = false;
        t->showStartPage = true;  fireAllInputs(); t->showStartPage = false;
        std::fprintf(stderr, "[test] Pre-frame & overlay input safety check PASSED!\n");
        const bool isYtVideo = (std::strstr(testUrl, "youtube.com/watch") != nullptr);
        int finishedWait = 0;
        int framesAtFinish = 0;
        uint32_t finishTicks = 0;
        for (int i = 0; i < 4000; ++i) {
            for (int gi = 0; gi < 8 && g_main_context_iteration(nullptr, FALSE); ++gi) {}
            if (t->needsFrameComplete) {
                t->needsFrameComplete = false;
                wpe_view_backend_exportable_fdo_dispatch_frame_complete(t->exportable);
            }
            if (t->loadFinished) {
                if (finishedWait == 0) {
                    framesAtFinish = t->framesReceived;
                    finishTicks = SDL_GetTicks();
                }
                finishedWait++;
                if (isYtVideo) {
                    if (finishedWait >= 800) break; // ~8s playback measurement window
                } else {
                    if (finishedWait > 150 && t->framesReceived >= 2) break;
                    if (finishedWait > 600) break;
                }
            }
            usleep(10000);
        }
        if (isYtVideo && finishTicks > 0) {
            uint32_t elapsedMs = std::max<uint32_t>(1, SDL_GetTicks() - finishTicks);
            int deltaFrames = t->framesReceived - framesAtFinish;
            double fps = (static_cast<double>(deltaFrames) * 1000.0) / static_cast<double>(elapsedMs);
            std::fprintf(stderr, "[test] YouTube playback check: elapsed_ms=%u delta_frames=%d total_frames=%d fps=%.2f\n",
                         elapsedMs, deltaFrames, t->framesReceived, fps);
        }
        std::fprintf(stderr, "[test] Result: title='%s' uri='%s' frames=%d loadFinished=%d zoom=%d cookies=%d session=%d\n",
                     t->title.c_str(), t->url.c_str(), t->framesReceived, t->loadFinished ? 1 : 0,
                     t->zoomPct,
                     fs::exists(app.dataDir + "/cookies.sqlite") ? 1 : 0,
                     fs::exists(app.dataDir + "/session.txt") ? 1 : 0);
        int nonWhite = 0;
        uint32_t firstPx = t->rgbaBuf.empty() ? 0 : t->rgbaBuf[0];
        uint32_t midPx = t->rgbaBuf.size() > 10000 ? t->rgbaBuf[10000] : 0;
        for (uint32_t p : t->rgbaBuf) {
            if (p != 0xFFFFFFFFu && p != 0x00000000u) nonWhite++;
        }
        std::fprintf(stderr, "[test] Non-blank pixels in %dx%d frame: %d (px0=0x%08X mid=0x%08X)\n",
                     g_panelW, g_panelH, nonWhite, firstPx, midPx);
        bool ok = (t->loadFinished && t->framesReceived > 0 && nonWhite > 1000);
        if (ok && posArgs.size() > 1) {
            const char* url2 = posArgs[1];
            std::fprintf(stderr, "[test] Navigating in-tab to second domain: %s (1GB=%d)...\n",
                         url2, app.isProfile1Gb() ? 1 : 0);
            app.navigate(url2);
            int w2 = 0;
            for (int i = 0; i < 4000; ++i) {
                for (int gi = 0; gi < 8 && g_main_context_iteration(nullptr, FALSE); ++gi) {}
                if (t->needsFrameComplete) {
                    t->needsFrameComplete = false;
                    wpe_view_backend_exportable_fdo_dispatch_frame_complete(t->exportable);
                }
                if (t->loadFinished) {
                    w2++;
                    if (w2 > 150 && t->framesReceived >= 1) break;
                    if (w2 > 600) break;
                }
                usleep(10000);
            }
            std::fprintf(stderr, "[test] 2nd nav result: title='%s' uri='%s' frames=%d loadFinished=%d\n",
                         t->title.c_str(), t->url.c_str(), t->framesReceived, t->loadFinished ? 1 : 0);
            ok = (t->loadFinished && t->framesReceived > 0);
            if (ok) {
                std::fprintf(stderr, "[test] Stress-testing multi-tab open, switch, and closeTab...\n");
                app.newTab("https://example.com");
                app.newTab("https://lite.duckduckgo.com/");
                for (int i = 0; i < 120; ++i) {
                    for (int gi = 0; gi < 8 && g_main_context_iteration(nullptr, FALSE); ++gi) {}
                    usleep(5000);
                }
                app.switchTabTo(0);
                app.closeTab(2);
                app.closeTab(1);
                for (int i = 0; i < 60; ++i) {
                    for (int gi = 0; gi < 8 && g_main_context_iteration(nullptr, FALSE); ++gi) {}
                    usleep(5000);
                }
                app.flushPendingDiskWrites();
                std::fprintf(stderr, "[test] Multi-tab closeTab stress test PASSED (remaining tabs=%zu)!\n", app.tabs.size());
            }
        }
        app.flushPendingDiskWrites();
        return ok ? 0 : 2;
    }

    // Prevent SDL2 from synthesizing stretched 1280x480 mouse/touch events from raw touchscreens (we poll calibrated dual-panel evdev directly!)
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    // Dynamic dual-panel detection:
    // - Native BananaOS KMSDRM exposes 2 independent displays (display 0 = top panel, display 1 = bottom panel)
    // - Single-display fallback splits 1280x480 / 2048x768 side-by-side
    const char* vidDriver = SDL_GetCurrentVideoDriver();
    int numDisplays = SDL_GetNumVideoDisplays();
    std::fprintf(stderr, "[display] SDL driver='%s' displays=%d\n", vidDriver ? vidDriver : "?", numDisplays);
    for (int di = 0; di < numDisplays; ++di) {
        SDL_Rect dr{};
        SDL_GetDisplayBounds(di, &dr);
        const char* dn = SDL_GetDisplayName(di);
        std::fprintf(stderr, "[display] #%d '%s' bounds=%d,%d %dx%d\n",
                     di, dn ? dn : "?", dr.x, dr.y, dr.w, dr.h);
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    SDL_Window* window = nullptr;       // Top panel window (or combined window in single-display fallback)
    SDL_Window* windowBottom = nullptr; // Bottom panel window in native dual-display KMSDRM mode

    if (numDisplays >= 2) {
        SDL_Rect rTop{};
        if (SDL_GetDisplayBounds(0, &rTop) == 0 && rTop.w >= 320 && rTop.h >= 240) {
            g_panelW = rTop.w;
            g_panelH = rTop.h;
        }
        window = SDL_CreateWindow(
            "BananaBrowser: top",
            SDL_WINDOWPOS_UNDEFINED_DISPLAY(0), SDL_WINDOWPOS_UNDEFINED_DISPLAY(0),
            g_panelW, g_panelH,
            SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_OPENGL
        );
        windowBottom = SDL_CreateWindow(
            "BananaBrowser: bottom",
            SDL_WINDOWPOS_UNDEFINED_DISPLAY(1), SDL_WINDOWPOS_UNDEFINED_DISPLAY(1),
            g_panelW, g_panelH,
            SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_OPENGL
        );
        if (window && windowBottom) {
            g_dualWindows = true;
            SDL_GetWindowSize(window, &g_panelW, &g_panelH);
            g_totalW = g_panelW * 2;
            g_uiScale = static_cast<float>(g_panelH) / 480.0f;
        } else {
            if (windowBottom) { SDL_DestroyWindow(windowBottom); windowBottom = nullptr; }
            if (window) { SDL_DestroyWindow(window); window = nullptr; }
            g_dualWindows = false;
        }
    }

    if (!g_dualWindows) {
        if (!captureDir.empty()) {
            g_panelW = 640;
            g_panelH = 480;
            g_totalW = 1280;
            g_uiScale = 1.0f;
        } else {
            SDL_Rect dispRect{};
            if (SDL_GetDisplayBounds(0, &dispRect) == 0 && dispRect.w >= 640 && dispRect.h >= 480) {
                g_totalW = dispRect.w;
                g_panelH = dispRect.h;
                g_panelW = dispRect.w / 2;
                g_uiScale = static_cast<float>(g_panelH) / 480.0f;
            }
        }
        window = SDL_CreateWindow(
            "BananaBrowser",
            SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
            g_totalW, g_panelH,
            SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN
        );
    }

    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    app.cursorX = g_panelW * 0.5f;
    app.cursorY = g_panelH * 0.5f;
    std::fprintf(stderr, "[display] Mode=%s total=%dx%d panel=%dx%d web=%dx%d uiScale=%.2f\n",
                 g_dualWindows ? "DUAL-KMSDRM" : "SINGLE-SURFACE",
                 g_totalW, g_panelH, g_panelW, g_panelH, g_webW, g_webH, g_uiScale);

    SDL_GLContext gl_context = SDL_GL_CreateContext(window);
    if (!gl_context) {
        std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
        if (windowBottom) SDL_DestroyWindow(windowBottom);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_GL_MakeCurrent(window, gl_context);
    SDL_GL_SetSwapInterval(1);

    SDL_GLContext gl_contextBottom = gl_context;
    if (g_dualWindows && windowBottom) {
        if (SDL_GL_MakeCurrent(windowBottom, gl_context) != 0) {
            SDL_GL_MakeCurrent(window, gl_context);
            SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
            gl_contextBottom = SDL_GL_CreateContext(windowBottom);
            if (!gl_contextBottom) {
                std::fprintf(stderr, "[gl] Warning: bottom shared context failed (%s), reusing primary\n", SDL_GetError());
                gl_contextBottom = gl_context;
            }
        }
        SDL_GL_MakeCurrent(window, gl_context);
    }

    const char* glVendor = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
    const char* glRenderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* glExts = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    g_hasBgraExt = (glExts && std::strstr(glExts, "GL_EXT_texture_format_BGRA8888") != nullptr);
    if (glRenderer) app.glRendererStr = glRenderer;
    std::fprintf(stderr, "[gl] Vendor=%s | Renderer=%s | BGRA_EXT=%d\n",
                 glVendor ? glVendor : "?", glRenderer ? glRenderer : "?", g_hasBgraExt ? 1 : 0);

    EGLDisplay eglDpy = eglGetCurrentDisplay();
    g_eglDpy = eglDpy;
    const char* eglExts = (eglDpy != EGL_NO_DISPLAY) ? eglQueryString(eglDpy, EGL_EXTENSIONS) : nullptr;
    const bool hasWlBind = (eglExts && std::strstr(eglExts, "EGL_WL_bind_wayland_display") != nullptr);
    const bool hasDmabufImport = (eglExts && std::strstr(eglExts, "EGL_EXT_image_dma_buf_import") != nullptr);
    g_hasDmabufModifiers = (eglExts && std::strstr(eglExts, "EGL_EXT_image_dma_buf_import_modifiers") != nullptr);
    std::fprintf(stderr, "[egl] WL_bind=%d | dmabuf_import=%d | modifiers=%d\n",
                 hasWlBind ? 1 : 0, hasDmabufImport ? 1 : 0, g_hasDmabufModifiers ? 1 : 0);

    g_glEGLImageTargetTexture2DOES = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
        eglGetProcAddress("glEGLImageTargetTexture2DOES")
    );
    g_eglCreateImageKHR = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
    g_eglDestroyImageKHR = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));

    // Circuit breaker (/tmp/banana_state.lock): if previous session crashed during EGL/DMA-BUF init before first frame,
    // automatically bypass HW EGL/DMA-BUF for this session!
    std::string prevLock = ReadStateLock();
    bool circuitBreakSw = false;
    if (prevLock == "egl_init") {
        circuitBreakSw = true;
        ClearStateLock();
        std::fprintf(stderr, "[circuit-breaker] Previous session crashed during 'egl_init' — falling back to SHM software mode for this session!\n");
    }

    const char* forceSw = std::getenv("BANANA_FORCE_SW");
    const bool allowHwGpu = (!app.safeMode && !circuitBreakSw && (!forceSw || forceSw[0] != '1'));
    if (allowHwGpu) {
        WriteStateLock("egl_init");
    }
    bool dmabufPoolReady = false;
    if (allowHwGpu && !hasWlBind && hasDmabufImport &&
        eglDpy != EGL_NO_DISPLAY && g_glEGLImageTargetTexture2DOES && g_eglCreateImageKHR && g_eglDestroyImageKHR) {
        g_drmRenderFd = ::open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
        if (g_drmRenderFd >= 0) {
            g_gbmDev = gbm_create_device(g_drmRenderFd);
            if (g_gbmDev && wpe_fdo_initialize_dmabuf()) {
                dmabufPoolReady = true;
            } else {
                if (g_gbmDev) { gbm_device_destroy(g_gbmDev); g_gbmDev = nullptr; }
                ::close(g_drmRenderFd); g_drmRenderFd = -1;
            }
        }
    }
    if (dmabufPoolReady) {
        app.useDmabufPool = true;
        app.useEgl = true;
        setenv("BANANA_USE_HW_GPU", "1", 1);
        unsetenv("WEBKIT_SKIA_GPU_PAINTING_THREADS");
        std::fprintf(stderr, "[wpe] Hardware DMA-BUF Pool zero-copy mode ENABLED (no WL_bind needed)!\n");
    } else if (allowHwGpu &&
        eglDpy != EGL_NO_DISPLAY &&
        g_glEGLImageTargetTexture2DOES != nullptr &&
        wpe_fdo_initialize_for_egl_display(eglDpy)) {
        app.useEgl = true;
        setenv("BANANA_USE_HW_GPU", "1", 1);
        unsetenv("WEBKIT_SKIA_GPU_PAINTING_THREADS");
        std::fprintf(stderr, "[wpe] Hardware EGL/DMA-BUF zero-copy mode ENABLED!\n");
    } else {
        ClearStateLock();
        app.useEgl = false;
        unsetenv("BANANA_USE_HW_GPU");
        wpe_fdo_initialize_shm();
        std::fprintf(stderr, "[wpe] Using SHM software fallback mode.\n");
    }

    initWebContext();

    std::vector<SDL_GameController*> pads;
    std::vector<SDL_Joystick*> rawJoys;
    std::unordered_map<SDL_JoystickID, bool> isManagedController;
    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        bool isGc = SDL_IsGameController(i);
        const char* jname = SDL_JoystickNameForIndex(i);
        if (isGc) {
            if (auto* pad = SDL_GameControllerOpen(i)) {
                pads.push_back(pad);
                SDL_Joystick* j = SDL_GameControllerGetJoystick(pad);
                if (j) isManagedController[SDL_JoystickInstanceID(j)] = true;
                std::fprintf(stderr, "[pad] #%d GameController '%s'\n", i, jname ? jname : "?");
            }
        } else {
            if (auto* joy = SDL_JoystickOpen(i)) {
                rawJoys.push_back(joy);
                std::fprintf(stderr, "[pad] #%d RawJoystick '%s' btns=%d axes=%d hats=%d\n",
                             i, jname ? jname : "?",
                             SDL_JoystickNumButtons(joy), SDL_JoystickNumAxes(joy), SDL_JoystickNumHats(joy));
            }
        }
    }

    IMGUI_CHECKVERSION();
    ImGuiContext* imguiCtxBottom = ImGui::CreateContext();
    ImGui::SetCurrentContext(imguiCtxBottom);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    LoadFonts(app);
    ApplyBananaTheme(app.theme, app.accentIdx);

    if (g_dualWindows && windowBottom) {
        SDL_GL_MakeCurrent(windowBottom, gl_contextBottom);
        ImGui_ImplSDL2_InitForOpenGL(windowBottom, gl_contextBottom);
        ImGui_ImplOpenGL3_Init("#version 100");
        ImGui_ImplOpenGL3_NewFrame();
    } else {
        ImGui_ImplSDL2_InitForOpenGL(window, gl_context);
        ImGui_ImplOpenGL3_Init("#version 100");
        ImGui_ImplOpenGL3_NewFrame();
    }

    ImGuiContext* imguiCtxTop = nullptr;
    if (g_dualWindows && windowBottom) {
        imguiCtxTop = ImGui::CreateContext(io.Fonts);
        ImGui::SetCurrentContext(imguiCtxTop);
        ImGuiIO& topIo = ImGui::GetIO();
        topIo.IniFilename = nullptr;
        topIo.FontDefault = app.fontRegular;
        topIo.DisplaySize = ImVec2(static_cast<float>(g_panelW), static_cast<float>(g_panelH));
        ApplyBananaTheme(app.theme, app.accentIdx);
        SDL_GL_MakeCurrent(window, gl_context);
        ImGui_ImplOpenGL3_Init("#version 100");
        ImGui_ImplOpenGL3_NewFrame();
        ImGui::SetCurrentContext(imguiCtxBottom);
    }
    // Free temporary CPU RGBA copy of font atlas now that GPU texture is uploaded!
    io.Fonts->ClearTexData();
    malloc_trim(0);
    SDL_GL_MakeCurrent(window, gl_context);

    std::vector<TouchDevice> touchDevs = OpenTouchDevices();
    EvdevGamepad evdevPad = OpenEvdevGamepad();

    app.clockStr = GetClockText();
    app.battery = ReadBatteryStatus();
    app.lastSysPollMs = SDL_GetTicks();
    app.lastActivityMs = SDL_GetTicks();
    app.lastBottomTouchMs = SDL_GetTicks();
    app.restoreSessionOrDefault();

    if (!captureDir.empty() && !g_dualWindows) {
        fs::create_directories(captureDir);
        app.lang = Lang::En;
        app.theme = ThemeMode::Dark;
        app.accentIdx = 0;
        app.clockStr = "14:32";
        app.battery.percent = 84;
        app.battery.charging = false;
        app.showPerfMonitor = false;
        ApplyBananaTheme(app.theme, app.accentIdx);

        auto saveRegionPpm = [&](const std::string& path, int rx, int ry, int rw, int rh) {
            std::vector<unsigned char> rgba(static_cast<size_t>(rw) * rh * 4);
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(rx, ry, rw, rh, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
            std::ofstream out(path, std::ios::binary);
            out << "P6\n" << rw << " " << rh << "\n255\n";
            std::vector<unsigned char> rowRgb(static_cast<size_t>(rw) * 3);
            for (int y = rh - 1; y >= 0; --y) {
                const unsigned char* src = rgba.data() + static_cast<size_t>(y) * rw * 4;
                for (int x = 0; x < rw; ++x) {
                    rowRgb[x * 3 + 0] = src[x * 4 + 0];
                    rowRgb[x * 3 + 1] = src[x * 4 + 1];
                    rowRgb[x * 3 + 2] = src[x * 4 + 2];
                }
                out.write(reinterpret_cast<const char*>(rowRgb.data()), static_cast<std::streamsize>(rowRgb.size()));
            }
        };

        auto renderShot = [&](const char* name) {
            for (int f = 0; f < 3; ++f) {
                ImGui_ImplOpenGL3_NewFrame();
                ImGui_ImplSDL2_NewFrame();
                ImGui::NewFrame();
                DrawTopScreen(app);
                DrawBottomScreen(app);
                ImGui::Render();
                glViewport(0, 0, g_totalW, g_panelH);
                glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            }
            saveRegionPpm(captureDir + "/" + name + "_top.ppm", 0, 0, g_panelW, g_panelH);
            saveRegionPpm(captureDir + "/" + name + "_bottom.ppm", g_panelW, 0, g_panelW, g_panelH);
            std::fprintf(stderr, "[capture] Saved %s (%dx%d x2)\n", name, g_panelW, g_panelH);
        };

        // Populate realistic demo state (bookmarks & tab)
        app.bookmarks = {
            {"YouTube", "https://m.youtube.com/", BookmarkUaMode::Mobile, false, false},
            {"RetroAchievements", "https://retroachievements.org/", BookmarkUaMode::Default, false, false},
            {"Wikipedia", "https://en.m.wikipedia.org/", BookmarkUaMode::Mobile, true, false},
            {"DuckDuckGo Lite", "https://lite.duckduckgo.com/", BookmarkUaMode::Default, false, true},
            {"Discord", "https://discord.com/app", BookmarkUaMode::Desktop, false, false},
            {"Telegram Web", "https://web.telegram.org/k/", BookmarkUaMode::Default, false, false},
            {"GitHub", "https://github.com/belzerra/BananaBrowser", BookmarkUaMode::Default, false, false},
            {"GameFAQs", "https://gamefaqs.gamespot.com/", BookmarkUaMode::Mobile, true, true},
            {"Internet Archive", "https://archive.org/", BookmarkUaMode::Default, false, false}
        };
        app.currentTab()->showStartPage = true;
        app.currentTab()->title = "New Tab";
        app.userName = "Player";

        // 1. Start Page + Keyboard
        app.showWelcome = false;
        app.showWhatsNew = false;
        app.mode = DeckMode::Keyboard;
        app.trackpadMode = false;
        app.typeToPage = false;
        app.cursorVisible = false;
        renderShot("01_start_keyboard");

        // 2. Language Select (Welcome Step 1)
        app.showWelcome = true;
        app.welcomeStep = 1;
        app.welcomeStepStartMs = 0;
        app.welcomeFocusIdx = 1;
        renderShot("02_language_select");

        // 3. Trackpad & Scroll Strip
        app.showWelcome = false;
        app.mode = DeckMode::Keyboard;
        app.trackpadMode = true;
        app.cursorVisible = true;
        app.cursorX = g_panelW * 0.56f;
        app.cursorY = g_panelH * 0.52f;
        app.cursorLastMoveMs = SDL_GetTicks();
        renderShot("03_trackpad");

        // 4. Library -> Bookmarks (JS ON/OFF, Mode, Reader)
        app.trackpadMode = false;
        app.cursorVisible = false;
        app.mode = DeckMode::Library;
        app.libSub = LibrarySubTab::Bookmarks;
        app.libRowIdx = 0;
        renderShot("04_library_bookmarks");

        // 5. Dual-Screen Settings Grid
        app.mode = DeckMode::Settings;
        app.settingsInCategory = false;
        app.settingsRowIdx = 0;
        renderShot("05_settings_grid");

        // 6. What's New (v0.0.8)
        app.mode = DeckMode::Keyboard;
        app.showWhatsNew = true;
        renderShot("06_whats_new");

        app.running = false;
    }

    uint32_t lastRenderMs = 0;
    bool l2Held = false;
    bool r2Held = false;

    while (app.running) {
        uint32_t glibStart = SDL_GetTicks();
        for (int gi = 0; gi < 64 && g_main_context_iteration(nullptr, FALSE); ++gi) {
            if ((gi & 7) == 7 && (SDL_GetTicks() - glibStart >= 4)) break;
        }
        PollTouchDevices(touchDevs, app);

        uint32_t now = SDL_GetTicks();

        // Flush coalesced 60Hz touch drag scroll (1 smooth-scroll dispatch per frame instead of 120-250Hz packet flood!)
        if (std::abs(app.pendingScrollDx) > 0.01 || std::abs(app.pendingScrollDy) > 0.01) {
            app.dispatchSmoothScroll(app.pendingScrollDx, app.pendingScrollDy, app.pendingScrollX, app.pendingScrollY);
            app.pendingScrollDx = 0.0;
            app.pendingScrollDy = 0.0;
            app.lastActivityMs = now;
        }

        // Poll hardware ALSA volume (~6Hz) to display BananaOS Volume HUD when pressing Vol+ / Vol-
        if (now - app.lastVolPollMs >= 160) {
            app.lastVolPollMs = now;
            int vp = 0;
            bool vm = false;
            if (app.volMon.pollChanged(vp, vm)) {
                app.volHudPct = vp;
                app.volHudMuted = vm;
                app.volHudUntil = now + 1800;
                app.lastActivityMs = now;
            }
        }

        // Update live performance monitor ONLY when visible (avoids locking WPEWebProcess mmap_lock via smaps_rollup!)
        const bool enforceLowRam = app.isProfile1Gb();
        const bool wantPerfPoll = app.showPerfMonitor && !app.cinemaMode;
        if (wantPerfPoll && (now - app.lastPerfPollMs >= 1000u)) {
            app.lastPerfPollMs = now;
            app.perf.poll(now, enforceLowRam);
            if (app.mode == DeckMode::Keyboard) app.markBottomDirty(1);
        }

        // Lightweight O(1) /proc/meminfo RAM pressure check + debounced SD card session/history flush
        static uint32_t s_lastMemCheckMs = 0;
        if (now - s_lastMemCheckMs >= 3500u) {
            s_lastMemCheckMs = now;
            const size_t availMb = GetMemAvailableMb();
            if (enforceLowRam) {
                static uint32_t lastTrimMs = 0;
                static uint32_t lastWarnMs = 0;
                if (availMb < 180 && app.dataManager && (now - lastTrimMs >= 15000)) {
                    lastTrimMs = now;
                    malloc_trim(0);
                    webkit_website_data_manager_clear(
                        app.dataManager,
                        static_cast<WebKitWebsiteDataTypes>(WEBKIT_WEBSITE_DATA_MEMORY_CACHE),
                        0, nullptr, nullptr, nullptr
                    );
                    std::fprintf(stderr, "[mem] 1GB pressure trim (MemAvailable=%zuMB)\n", availMb);
                    std::fflush(stderr);
                }
                if (availMb < 110 && (now - lastWarnMs >= 30000)) {
                    lastWarnMs = now;
                    app.showTopToast(Tr(app.lang,
                                        "RAM baixa — site muito pesado para 1 GB",
                                        "Low RAM — very heavy site for 1 GB",
                                        "Poca RAM — sitio muy pesado para 1 GB",
                                        "Мало ОЗУ — тяжёлый сайт для 1 ГБ",
                                        "RAM faible — site très lourd pour 1 Go",
                                        "Wenig RAM — sehr schwere Seite für 1 GB"), 2800);
                }
            } else {
                static uint32_t lastTrim3GbMs = 0;
                if (availMb < 700 && app.dataManager && (now - lastTrim3GbMs >= 15000)) {
                    lastTrim3GbMs = now;
                    malloc_trim(0);
                    webkit_website_data_manager_clear(
                        app.dataManager,
                        static_cast<WebKitWebsiteDataTypes>(WEBKIT_WEBSITE_DATA_MEMORY_CACHE),
                        0, nullptr, nullptr, nullptr
                    );
                    std::fprintf(stderr, "[mem] 3GB pressure trim (MemAvailable=%zuMB)\n", availMb);
                    std::fflush(stderr);
                }
            }
        }
        if ((app.sessionDirty || app.historyDirty) && (now - app.lastDiskFlushMs >= 4000u)) {
            WebTab* ct = app.currentTab();
            if (!ct->loading && std::abs(app.scrollVelY) < 0.5f && !app.topTouchActive) {
                app.lastDiskFlushMs = now;
                app.flushPendingDiskWrites();
            }
        }

        // Keep URL / profile-name block cursor blinking smoothly while bottom screen is idle
        if (!app.cinemaMode && app.mode == DeckMode::Keyboard && (!app.typeToPage || app.editingProfileName)) {
            static uint32_t lastBlinkPhase = 0;
            uint32_t blinkPhase = now / 520u;
            if (blinkPhase != lastBlinkPhase) {
                lastBlinkPhase = blinkPhase;
                app.markBottomDirty(1);
            }
        }

        // Update clock, battery & background tab hibernation every 10 seconds (persistent DISK_CACHE is preserved)
        if (now - app.lastSysPollMs >= 10000) {
            app.lastSysPollMs = now;
            app.clockStr = GetClockText();
            app.battery = ReadBatteryStatus();
            app.hibernateInactiveTabs();
            app.markBottomDirty(2);
        }

        // Apply debounced zoom, auto-sleep bottom screen & smart temporary CPU boost while loading
        WebTab* curTab = app.currentTab();
        app.cpuBoost.update((!curTab->is_hibernated && curTab->loading) || curTab->startPageLoading, now);
        if (app.bottomAutoOffSec > 0 && !app.cinemaMode && !app.editingProfileName &&
            app.mode != DeckMode::Settings && app.mode != DeckMode::Library && !app.showWelcome &&
            (now - app.lastBottomTouchMs >= static_cast<uint32_t>(app.bottomAutoOffSec) * 1000u)) {
            app.setCinemaMode(true);
        }
        if (curTab->zoomDirty && now >= curTab->zoomApplyAtMs) {
            curTab->zoomDirty = false;
            if (!app.isFullscreen && !curTab->is_hibernated && curTab->webView) {
                webkit_web_view_set_zoom_level(curTab->webView, curTab->zoomPct / 100.0);
            }
        }

        // Smooth background-load handoff: transition from Start Page to WebView once loaded, painted, or after 8s safety cap!
        if (curTab->showStartPage && curTab->startPageLoading) {
            bool finishedReady = (curTab->loadFinished && curTab->startPageFinishAtMs > 0 &&
                                  ((curTab->framesReceived > 0 && now >= curTab->startPageFinishAtMs) ||
                                   (now >= curTab->startPageFinishAtMs + 650)));
            bool paintedReady = (curTab->framesReceived >= 2 && curTab->loadProgress >= 0.70 &&
                                 curTab->startPageNavStartMs > 0 && (now - curTab->startPageNavStartMs >= 2200));
            bool safetyTimeout = (curTab->startPageNavStartMs > 0 && (now - curTab->startPageNavStartMs >= 8000));
            if (finishedReady || paintedReady || safetyTimeout) {
                curTab->showStartPage = false;
                curTab->startPageLoading = false;
                curTab->startPageFinishAtMs = 0;
                app.typeToPage = true;
                app.lastActivityMs = now;
            }
        }

        // Time-paced 60Hz smartphone kinetic momentum scrolling on top screen
        {
            static uint32_t s_lastFlingMs = 0;
            if (!app.topTouchActive && (std::abs(app.scrollVelX) > 0.6f || std::abs(app.scrollVelY) > 0.6f)) {
                if (s_lastFlingMs == 0 || (now - s_lastFlingMs >= 14u)) {
                    float dtFling = (s_lastFlingMs > 0 && now > s_lastFlingMs)
                                        ? std::clamp((now - s_lastFlingMs) / 16.667f, 0.5f, 2.5f)
                                        : 1.0f;
                    s_lastFlingMs = now;
                    app.cpuBoost.touchBoost(now, 900);
                    app.dispatchSmoothScroll(app.scrollVelX * dtFling, app.scrollVelY * dtFling,
                                             app.pendingScrollX, app.pendingScrollY);
                    float decay = std::pow(0.915f, dtFling);
                    app.scrollVelX *= decay;
                    app.scrollVelY *= decay;
                    if (std::abs(app.scrollVelX) <= 0.6f) app.scrollVelX = 0.0f;
                    if (std::abs(app.scrollVelY) <= 0.6f) app.scrollVelY = 0.0f;
                    app.lastActivityMs = now;
                }
            } else {
                s_lastFlingMs = 0;
            }
        }

        // Left Analog Stick -> Top-screen virtual cursor (essential for RG DS+ non-touch top screen!)
        {
            static uint32_t lastStickMs = 0;
            float dtSec = (lastStickMs > 0 && now > lastStickMs)
                              ? std::min(0.05f, static_cast<float>(now - lastStickMs) / 1000.0f)
                              : 0.016f;
            lastStickMs = now;

            int ax = 0, ay = 0;
            if (evdevPad.fd >= 0) {
                ax = evdevPad.lx;
                ay = evdevPad.ly;
            } else {
                for (SDL_GameController* pad : pads) {
                    int lx = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
                    int ly = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
                    if (std::abs(lx) > std::abs(ax)) ax = lx;
                    if (std::abs(ly) > std::abs(ay)) ay = ly;
                }
                if (pads.empty()) {
                    for (SDL_Joystick* joy : rawJoys) {
                        if (SDL_JoystickNumAxes(joy) >= 2) {
                            int lx = SDL_JoystickGetAxis(joy, 0);
                            int ly = SDL_JoystickGetAxis(joy, 1);
                            if (std::abs(lx) > std::abs(ax)) ax = lx;
                            if (std::abs(ly) > std::abs(ay)) ay = ly;
                        }
                    }
                }
            }

            constexpr float kDead = 5500.0f;
            const bool onStartPage = !app.cinemaMode && app.mode == DeckMode::Keyboard && !app.editingProfileName &&
                                     !app.tabs.empty() && app.currentTab()->showStartPage && !app.currentTab()->startPageLoading;

            auto moveStartFocus = [&](int dx, int dy) {
                const int count = std::min<int>(static_cast<int>(app.bookmarks.size()), 9);
                app.cursorVisible = false;
                if (count == 0) {
                    app.startFocusIdx = -1;
                    return;
                }
                if (app.startFocusIdx < 0) {
                    if (dy > 0) app.startFocusIdx = 0;
                    else if (dx != 0) app.startFocusIdx = (dx > 0) ? 0 : (count - 1);
                } else {
                    int row = app.startFocusIdx / 3;
                    int col = app.startFocusIdx % 3;
                    if (dy < 0) {
                        if (row == 0) app.startFocusIdx = -1;
                        else app.startFocusIdx = (row - 1) * 3 + col;
                    } else if (dy > 0) {
                        int next = (row + 1) * 3 + col;
                        if (next < count) app.startFocusIdx = next;
                        else if ((row + 1) * 3 < count) app.startFocusIdx = count - 1;
                    } else if (dx != 0) {
                        int rowStart = row * 3;
                        int rowEnd = std::min(count - 1, rowStart + 2);
                        int rowLen = rowEnd - rowStart + 1;
                        int nextCol = ((app.startFocusIdx - rowStart) + dx + rowLen) % rowLen;
                        app.startFocusIdx = rowStart + nextCol;
                    }
                }
                app.lastActivityMs = now;
                app.startFocusChangeMs = now;
                app.markBottomDirty(1);
            };

            float mag = std::hypot(static_cast<float>(ax), static_cast<float>(ay));
            if (onStartPage) {
                static uint32_t lastStartStickMoveMs = 0;
                static int lastStartStickDir = 0;
                int dir = 0;
                constexpr int kStartStickThresh = 14000;
                if (std::abs(ax) > kStartStickThresh || std::abs(ay) > kStartStickThresh) {
                    if (std::abs(ax) >= std::abs(ay)) dir = (ax > 0) ? 1 : 2; // 1=R, 2=L
                    else dir = (ay > 0) ? 3 : 4; // 3=D, 4=U
                }
                if (dir == 0) {
                    lastStartStickDir = 0;
                } else if (dir != lastStartStickDir || (now - lastStartStickMoveMs >= 200)) {
                    lastStartStickDir = dir;
                    lastStartStickMoveMs = now;
                    if (dir == 1) moveStartFocus(+1, 0);
                    else if (dir == 2) moveStartFocus(-1, 0);
                    else if (dir == 3) moveStartFocus(0, +1);
                    else if (dir == 4) moveStartFocus(0, -1);
                }
            } else if (mag > kDead) {
                float norm = std::clamp((mag - kDead) / (32767.0f - kDead), 0.0f, 1.0f);
                float curved = norm * (0.35f + 0.65f * norm);
                float speed = 560.0f * g_uiScale;
                float vx = (static_cast<float>(ax) / mag) * curved * speed;
                float vy = (static_cast<float>(ay) / mag) * curved * speed;
                DispatchTopCursorMove(app, app.cursorX + vx * dtSec, app.cursorY + vy * dtSec);
            }

            // Right analog stick scrolling removed (RG DS+ has no right stick; phantom ABS_RX/RY axes could trigger unintended scroll)
        }

        // Check L2 (Cinema Mode) and R2 (Video Aspect Ratio cycle) analog triggers (only when evdevPad is not active!)
        if (evdevPad.fd < 0) {
            for (SDL_GameController* pad : pads) {
                int lt = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
                bool ld = (lt > 16000);
                if (ld && !l2Held) app.setCinemaMode(!app.cinemaMode);
                l2Held = ld;

                int rt = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
                bool rd = (rt > 16000);
                if (rd && !r2Held) app.cycleVideoAspect();
                r2Held = rd;
            }
        }

        auto onStartPageNow = [&]() -> bool {
            return !app.cinemaMode && app.mode == DeckMode::Keyboard && !app.editingProfileName &&
                   !app.tabs.empty() && app.currentTab()->showStartPage && !app.currentTab()->startPageLoading;
        };
        auto moveStartFocusPad = [&](int dx, int dy) {
            const int count = std::min<int>(static_cast<int>(app.bookmarks.size()), 9);
            app.cursorVisible = false;
            if (count == 0) {
                app.startFocusIdx = -1;
                return;
            }
            if (app.startFocusIdx < 0) {
                if (dy > 0) app.startFocusIdx = 0;
                else if (dx != 0) app.startFocusIdx = (dx > 0) ? 0 : (count - 1);
            } else {
                int row = app.startFocusIdx / 3;
                int col = app.startFocusIdx % 3;
                if (dy < 0) {
                    if (row == 0) app.startFocusIdx = -1;
                    else app.startFocusIdx = (row - 1) * 3 + col;
                } else if (dy > 0) {
                    int next = (row + 1) * 3 + col;
                    if (next < count) app.startFocusIdx = next;
                    else if ((row + 1) * 3 < count) app.startFocusIdx = count - 1;
                } else if (dx != 0) {
                    int rowStart = row * 3;
                    int rowEnd = std::min(count - 1, rowStart + 2);
                    int rowLen = rowEnd - rowStart + 1;
                    int nextCol = ((app.startFocusIdx - rowStart) + dx + rowLen) % rowLen;
                    app.startFocusIdx = rowStart + nextCol;
                }
            }
            app.lastActivityMs = now;
        };
        auto activateStartFocus = [&]() {
            const int count = std::min<int>(static_cast<int>(app.bookmarks.size()), 9);
            if (app.startFocusIdx >= 0 && app.startFocusIdx < count) {
                const auto& bm = app.bookmarks[app.startFocusIdx];
                app.editingProfileName = false;
                app.navigate(bm.url, bm.uaMode, bm.autoReader);
                app.typeToPage = true;
            } else {
                if (app.urlBuf[0] != '\0') {
                    app.editingProfileName = false;
                    app.navigate(app.urlBuf);
                    app.typeToPage = true;
                } else {
                    app.editingProfileName = false;
                    app.trackpadMode = false;
                    app.typeToPage = false;
                    app.markBottomDirty(3);
                }
            }
        };

        auto handlePadBtn = [&](int btn, bool down) {
            if (btn == SDL_CONTROLLER_BUTTON_LEFTSHOULDER) app.l1Held = down;
            if (btn == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) app.r1Held = down;
            const bool inMenu = !app.cinemaMode && (app.mode == DeckMode::Settings || app.mode == DeckMode::Library);
            const bool typingKb = !app.cinemaMode && (app.mode == DeckMode::Keyboard) && (!app.typeToPage || app.editingProfileName);
            const bool inWelcome = !app.cinemaMode && app.showWelcome && !app.editingProfileName;
            if (!down) {
                if (btn == SDL_CONTROLLER_BUTTON_LEFTSTICK) {
                    DispatchTopCursorClick(app, false, 1);
                } else if (btn == SDL_CONTROLLER_BUTTON_B && !inWelcome && !inMenu && !typingKb && (app.cursorVisible || app.trackpadMode)) {
                    DispatchTopCursorClick(app, false, 1);
                }
                return;
            }
            if ((btn == SDL_CONTROLLER_BUTTON_LEFTSHOULDER || btn == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) && app.l1Held && app.r1Held) {
                app.swapScreens = !app.swapScreens;
                g_swapScreens = app.swapScreens;
                if (app.cinemaMode) {
                    SetUiBacklightPower(false, app.swapScreens);
                }
                app.markTopDirty(3);
                app.markBottomDirty(4);
                app.showTopToast(
                    app.swapScreens
                        ? Tr(app.lang, "Telas trocadas (Web embaixo)", "Screens swapped (Web on bottom)", "Pantallas invertidas (Web abajo)", "Экраны поменяны (Веб внизу)", "Écrans inversés (Web en bas)", "Bildschirme getauscht (Web unten)")
                        : Tr(app.lang, "Telas normais (Web em cima)", "Normal screens (Web on top)", "Pantallas normales (Web arriba)", "Обычный режим (Веб сверху)", "Écrans normaux (Web en haut)", "Normale Ansicht (Web oben)"),
                    2000);
                return;
            }
            MarkUserActivity(app);
            if (!app.cinemaMode && (inMenu || typingKb || inWelcome || onStartPageNow())) {
                app.lastBottomTouchMs = now;
            }
            app.markBottomDirty(3);
            app.cpuBoost.touchBoost(now);

            if (app.showWhatsNew && !app.cinemaMode && !inWelcome) {
                if (btn == SDL_CONTROLLER_BUTTON_BACK) {
                    app.running = false;
                } else if (btn == SDL_CONTROLLER_BUTTON_A || btn == SDL_CONTROLLER_BUTTON_B || btn == SDL_CONTROLLER_BUTTON_START) {
                    DismissWhatsNew(app);
                } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
                    app.whatsNewScrollDelta -= Sx(56.0f);
                } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
                    app.whatsNewScrollDelta += Sx(56.0f);
                }
                return;
            }

            if (inWelcome) {
                if (btn == SDL_CONTROLLER_BUTTON_BACK) {
                    app.running = false;
                } else if (btn == SDL_CONTROLLER_BUTTON_START) {
                    if (app.welcomeStep < 5) {
                        app.welcomeStep++;
                        app.welcomeFocusIdx = 0;
                        app.welcomeStepStartMs = SDL_GetTicks();
                    } else {
                        FinishWelcomeOnboarding(app);
                    }
                } else if (btn == SDL_CONTROLLER_BUTTON_A) {
                    if (app.welcomeStep > 0) {
                        app.welcomeStep--;
                        app.welcomeFocusIdx = 0;
                        app.welcomeStepStartMs = SDL_GetTicks();
                    }
                } else if (btn == SDL_CONTROLLER_BUTTON_B) {
                    if (app.welcomeStep == 1) {
                        static const Lang kOrd[6] = {Lang::PtBr, Lang::En, Lang::Es, Lang::Ru, Lang::Fr, Lang::De};
                        app.lang = kOrd[std::clamp(app.welcomeFocusIdx, 0, 5)];
                        app.kbLayer = (app.lang == Lang::Ru) ? KbLayer::Cyrillic : KbLayer::Alpha;
                        app.applyWebContextLang();
                        app.saveSettings();
                        app.welcomeStep = 2;
                        app.welcomeFocusIdx = 0;
                        app.welcomeStepStartMs = SDL_GetTicks();
                    } else if (app.welcomeStep == 4) {
                        int fi = std::clamp(app.welcomeFocusIdx, 0, 7);
                        if (fi < 4) {
                            static const SearchEngine kEng[4] = {SearchEngine::Brave, SearchEngine::DuckDuckGo, SearchEngine::DdgLite, SearchEngine::Google};
                            app.searchEngine = kEng[fi];
                        } else if (fi == 4) app.mobileMode = true;
                        else if (fi == 5) app.mobileMode = false;
                        else if (fi == 6) app.adBlockEnabled = true;
                        else app.adBlockEnabled = false;
                        app.saveSettings();
                    } else if (app.welcomeStep < 5) {
                        app.welcomeStep++;
                        app.welcomeFocusIdx = 0;
                        app.welcomeStepStartMs = SDL_GetTicks();
                    } else {
                        FinishWelcomeOnboarding(app);
                    }
                } else if (app.welcomeStep == 1) {
                    int r = std::clamp(app.welcomeFocusIdx, 0, 5) / 2;
                    int c = std::clamp(app.welcomeFocusIdx, 0, 5) % 2;
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT || btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) c ^= 1;
                    else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) r = (r + 2) % 3;
                    else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) r = (r + 1) % 3;
                    app.welcomeFocusIdx = r * 2 + c;
                } else if (app.welcomeStep == 3) {
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) app.settingsRowIdx = (app.settingsRowIdx + 2) % 3;
                    else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) app.settingsRowIdx = (app.settingsRowIdx + 1) % 3;
                    else if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT || btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
                        int dir = (btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) ? +1 : -1;
                        if (app.settingsRowIdx == 0) app.theme = app.isDarkUi() ? ThemeMode::Light : ThemeMode::Dark;
                        else if (app.settingsRowIdx == 1) app.accentIdx = (app.accentIdx + dir + kAccentCount) % kAccentCount;
                        else app.adaptiveSiteColor = !app.adaptiveSiteColor;
                        app.saveSettings();
                    }
                } else if (app.welcomeStep == 4) {
                    int fi = std::clamp(app.welcomeFocusIdx, 0, 7);
                    if (btn == SDL_CONTROLLER_BUTTON_DPAD_LEFT || btn == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) {
                        if (fi < 4) fi = (fi & ~1) | (fi ^ 1);
                        else fi = (fi < 6) ? (fi + 2) : (fi - 2);
                    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_UP) {
                        fi = (fi + 6) % 8;
                    } else if (btn == SDL_CONTROLLER_BUTTON_DPAD_DOWN) {
                        fi = (fi + 2) % 8;
                    }
                    app.welcomeFocusIdx = fi;
                }
                return;
            }

            switch (btn) {
                case SDL_CONTROLLER_BUTTON_BACK:
                    app.running = false;
                    break;
                case SDL_CONTROLLER_BUTTON_LEFTSTICK:
                    DispatchTopCursorClick(app, true, 1);
                    break;
                case SDL_CONTROLLER_BUTTON_START:
                    if (app.editingProfileName) {
                        TriggerBananaKey(app, "DONE", "");
                    } else if (!app.cinemaMode) {
                        app.mode = (app.mode == DeckMode::Settings) ? DeckMode::Keyboard : DeckMode::Settings;
                        app.settingsInCategory = false;
                    }
                    break;
                case SDL_CONTROLLER_BUTTON_B:
                    // Physical A (BTN_EAST on Anbernic RG DS Nintendo layout)
                    if (inMenu) {
                        app.menuActivate = true;
                    } else if (!app.tabs.empty() && app.currentTab()->state == TabLifecycleState::ERROR) {
                        app.reloadErrorTab(app.currentTab());
                    } else if (onStartPageNow() && !app.cursorVisible) {
                        activateStartFocus();
                    } else if (!typingKb) {
                        if (app.cursorVisible || app.trackpadMode) {
                            DispatchTopCursorClick(app, true, 1);
                        } else if (app.spatialNav) {
                            app.dispatchKeySym(0xff0d, '\r');
                        }
                    }
                    break;
                case SDL_CONTROLLER_BUTTON_Y:
                    if (typingKb) {
                        TriggerBananaKey(app, "SPACE", " ");
                    } else if (!app.cinemaMode && app.mode == DeckMode::Library && app.libSub == LibrarySubTab::Bookmarks) {
                        if (!app.bookmarks.empty() && app.libRowIdx >= 0 && app.libRowIdx < static_cast<int>(app.bookmarks.size())) {
                            app.bookmarks[app.libRowIdx].autoReader = !app.bookmarks[app.libRowIdx].autoReader;
                            app.saveBookmarks();
                            app.markBottomDirty(3);
                        }
                    } else if (!inMenu) {
                        app.runPageJs(
                            "(()=>{var v=document.querySelector('video');if(!v)return;if(v.paused)v.play();else v.pause();})();"
                        );
                    }
                    break;
                case SDL_CONTROLLER_BUTTON_X:
                    if (typingKb) {
                        app.shiftOn = !app.shiftOn;
                    } else if (!app.cinemaMode && app.mode == DeckMode::Library && app.libSub == LibrarySubTab::Bookmarks) {
                        if (!app.bookmarks.empty() && app.libRowIdx >= 0 && app.libRowIdx < static_cast<int>(app.bookmarks.size())) {
                            int next = (static_cast<int>(app.bookmarks[app.libRowIdx].uaMode) + 1) % 3;
                            app.bookmarks[app.libRowIdx].uaMode = static_cast<BookmarkUaMode>(next);
                            app.saveBookmarks();
                            app.markBottomDirty(3);
                        }
                    } else if (!inMenu) {
                        app.toggleFullscreenNow();
                    }
                    break;
                case SDL_CONTROLLER_BUTTON_A:
                    // Physical B (BTN_SOUTH on Anbernic RG DS Nintendo layout)
                    if (inMenu) {
                        app.menuBack = true;
                    } else if (app.editingProfileName) {
                        app.userName = app.userNameBackup;
                        app.editingProfileName = false;
                        if (app.welcomeReturnAfterName) {
                            app.welcomeReturnAfterName = false;
                            app.showWelcome = true;
                        } else {
                            app.mode = DeckMode::Settings;
                            app.settingsInCategory = true;
                        }
                    } else if (typingKb) {
                        app.typeToPage = true;
                    } else if (app.isFullscreen) {
                        app.exitFullscreenNow();
                    } else if (app.currentTab()->webView) {
                        // Close SPA media overlays (e.g. Telegram Web .media-viewer-whole) via Escape/close before navigating back!
                        WebKitWebView* wv = app.currentTab()->webView;
                        if (app.currentTab()->url.find("telegram.org") != std::string::npos) {
                            app.dispatchKeySym(0xff1b, 0x1b);
                            app.runPageJs("(()=>{var m=document.querySelector('.media-viewer-whole, .popup.active');if(m){var b=m.querySelector('.btn-icon.tgico-close, .media-viewer-close');if(b)b.click();else if(history.length>1)history.back();}else if(history.length>1)history.back();})();");
                        } else if (webkit_web_view_can_go_back(wv)) {
                            webkit_web_view_go_back(wv);
                        }
                    }
                    break;
                case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
                    if (inMenu) app.menuValDelta = -1;
                    else if (onStartPageNow()) moveStartFocusPad(-1, 0);
                    else if (app.spatialNav && !typingKb) app.dispatchKeySym(0xff51, 0);
                    else app.runPageJs("(()=>{var v=document.querySelector('video');if(v)v.currentTime=Math.max(0,v.currentTime-10);})();");
                    break;
                case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
                    if (inMenu) app.menuValDelta = +1;
                    else if (onStartPageNow()) moveStartFocusPad(+1, 0);
                    else if (app.spatialNav && !typingKb) app.dispatchKeySym(0xff53, 0);
                    else app.runPageJs("(()=>{var v=document.querySelector('video');if(v)v.currentTime=Math.min(v.duration||1e9,v.currentTime+10);})();");
                    break;
                case SDL_CONTROLLER_BUTTON_DPAD_UP:
                    if (inMenu) app.menuNavDelta = -1;
                    else if (onStartPageNow()) moveStartFocusPad(0, -1);
                    else if (app.spatialNav && !typingKb) app.dispatchKeySym(0xff52, 0);
                    else app.dispatchSmoothScroll(0.0, 120.0);
                    break;
                case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
                    if (inMenu) app.menuNavDelta = +1;
                    else if (onStartPageNow()) moveStartFocusPad(0, +1);
                    else if (app.spatialNav && !typingKb) app.dispatchKeySym(0xff54, 0);
                    else app.dispatchSmoothScroll(0.0, -120.0);
                    break;
                case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
                    app.switchTabTo(app.activeTabIdx - 1);
                    break;
                case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
                    app.switchTabTo(app.activeTabIdx + 1);
                    break;
                default:
                    break;
            }
        };

        // Direct Linux evdev gamepad polling (works on BananaOS 0.8+ even when SDL_VIDEODRIVER=offscreen drops SDL pad events!)
        if (evdevPad.fd >= 0) {
            struct input_event ev{};
            while (::read(evdevPad.fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
                if (ev.type == EV_KEY) {
                    bool down = (ev.value != 0);
                    if (ev.value == 2) continue; // ignore key repeat
                    switch (ev.code) {
                        case BTN_SOUTH:  handlePadBtn(SDL_CONTROLLER_BUTTON_A, down); break;
                        case BTN_EAST:   handlePadBtn(SDL_CONTROLLER_BUTTON_B, down); break;
                        case BTN_NORTH:  handlePadBtn(SDL_CONTROLLER_BUTTON_X, down); break;
                        case BTN_WEST:   handlePadBtn(SDL_CONTROLLER_BUTTON_Y, down); break;
                        case BTN_TL:     handlePadBtn(SDL_CONTROLLER_BUTTON_LEFTSHOULDER, down); break;
                        case BTN_TR:     handlePadBtn(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, down); break;
                        case BTN_TL2:    if (down && !evdevPad.l2Down) app.setCinemaMode(!app.cinemaMode); evdevPad.l2Down = down; break;
                        case BTN_TR2:    if (down && !evdevPad.r2Down) app.cycleVideoAspect(); evdevPad.r2Down = down; break;
                        case BTN_SELECT: handlePadBtn(SDL_CONTROLLER_BUTTON_BACK, down); break;
                        case BTN_START:  handlePadBtn(SDL_CONTROLLER_BUTTON_START, down); break;
                        case BTN_THUMBL: handlePadBtn(SDL_CONTROLLER_BUTTON_LEFTSTICK, down); break;
                        case BTN_DPAD_UP:    handlePadBtn(SDL_CONTROLLER_BUTTON_DPAD_UP, down); break;
                        case BTN_DPAD_DOWN:  handlePadBtn(SDL_CONTROLLER_BUTTON_DPAD_DOWN, down); break;
                        case BTN_DPAD_LEFT:  handlePadBtn(SDL_CONTROLLER_BUTTON_DPAD_LEFT, down); break;
                        case BTN_DPAD_RIGHT: handlePadBtn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT, down); break;
                        default: break;
                    }
                } else if (ev.type == EV_ABS) {
                    if (ev.code == ABS_X) evdevPad.lx = NormalizeEvdevAxis(ev.value, evdevPad.absMin[ABS_X], evdevPad.absMax[ABS_X]);
                    else if (ev.code == ABS_Y) evdevPad.ly = NormalizeEvdevAxis(ev.value, evdevPad.absMin[ABS_Y], evdevPad.absMax[ABS_Y]);
                    else if (ev.code == ABS_HAT0X) {
                        if (ev.value < 0 && evdevPad.hatX >= 0) handlePadBtn(SDL_CONTROLLER_BUTTON_DPAD_LEFT, true);
                        else if (ev.value > 0 && evdevPad.hatX <= 0) handlePadBtn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT, true);
                        evdevPad.hatX = ev.value;
                    } else if (ev.code == ABS_HAT0Y) {
                        if (ev.value < 0 && evdevPad.hatY >= 0) handlePadBtn(SDL_CONTROLLER_BUTTON_DPAD_UP, true);
                        else if (ev.value > 0 && evdevPad.hatY <= 0) handlePadBtn(SDL_CONTROLLER_BUTTON_DPAD_DOWN, true);
                        evdevPad.hatY = ev.value;
                    } else if (ev.code == ABS_Z) {
                        bool ld = (ev.value > (evdevPad.absMin[ABS_Z] + evdevPad.absMax[ABS_Z]) / 2);
                        if (ld && !evdevPad.l2Down) app.setCinemaMode(!app.cinemaMode);
                        evdevPad.l2Down = ld;
                    } else if (ev.code == ABS_RZ) {
                        bool rd = (ev.value > (evdevPad.absMin[ABS_RZ] + evdevPad.absMax[ABS_RZ]) / 2);
                        if (rd && !evdevPad.r2Down) app.cycleVideoAspect();
                        evdevPad.r2Down = rd;
                    }
                }
            }
        }

        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            // When hardware evdev touchscreens are open, ignore SDL2's uncalibrated 1280x480 touch/mouse duplicates
            // (this stopped clicks on the bottom screen and lit up the '-' zoom button when dragging on the top screen!)
            if (!touchDevs.empty() && (
                    event.type == SDL_MOUSEMOTION ||
                    event.type == SDL_MOUSEBUTTONDOWN ||
                    event.type == SDL_MOUSEBUTTONUP ||
                    event.type == SDL_FINGERDOWN ||
                    event.type == SDL_FINGERUP ||
                    event.type == SDL_FINGERMOTION)) {
                continue;
            }
            if (event.type != SDL_JOYAXISMOTION && event.type != SDL_CONTROLLERAXISMOTION &&
                event.type != SDL_JOYBALLMOTION) {
                MarkUserActivity(app);
                if (!app.cinemaMode && (app.mode == DeckMode::Settings || app.mode == DeckMode::Library || app.showWelcome || onStartPageNow())) {
                    app.lastBottomTouchMs = now;
                }
                if (event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_CONTROLLERBUTTONUP ||
                    event.type == SDL_JOYBUTTONDOWN || event.type == SDL_JOYBUTTONUP ||
                    event.type == SDL_JOYHATMOTION || event.type == SDL_KEYDOWN ||
                    event.type == SDL_KEYUP || event.type == SDL_TEXTINPUT ||
                    event.type == SDL_WINDOWEVENT) {
                    app.markBottomDirty(3);
                }
            }
            if (event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_JOYBUTTONDOWN ||
                event.type == SDL_JOYHATMOTION || event.type == SDL_KEYDOWN || event.type == SDL_MOUSEBUTTONDOWN) {
                app.cpuBoost.touchBoost(now);
            }
            ImGui_ImplSDL2_ProcessEvent(&event);
            if (event.type == SDL_QUIT) {
                app.running = false;
            } else if (event.type == SDL_KEYDOWN) {
                if (event.key.keysym.sym == SDLK_ESCAPE) app.running = false;
            } else if ((event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_CONTROLLERBUTTONUP) && evdevPad.fd < 0) {
                handlePadBtn(event.cbutton.button, event.type == SDL_CONTROLLERBUTTONDOWN);
            } else if ((event.type == SDL_JOYBUTTONDOWN || event.type == SDL_JOYBUTTONUP) && evdevPad.fd < 0 && !isManagedController[event.jbutton.which]) {
                bool down = (event.type == SDL_JOYBUTTONDOWN);
                switch (event.jbutton.button) {
                    case 0: handlePadBtn(SDL_CONTROLLER_BUTTON_A, down); break;
                    case 1: handlePadBtn(SDL_CONTROLLER_BUTTON_B, down); break;
                    case 2: handlePadBtn(SDL_CONTROLLER_BUTTON_X, down); break;
                    case 3: handlePadBtn(SDL_CONTROLLER_BUTTON_Y, down); break;
                    case 4: handlePadBtn(SDL_CONTROLLER_BUTTON_LEFTSHOULDER, down); break;
                    case 5: handlePadBtn(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, down); break;
                    case 6: if (down) app.setCinemaMode(!app.cinemaMode); break;
                    case 7: if (down) app.cycleVideoAspect(); break;
                    case 8: handlePadBtn(SDL_CONTROLLER_BUTTON_BACK, down); break;
                    case 9: handlePadBtn(SDL_CONTROLLER_BUTTON_START, down); break;
                    default: break;
                }
            } else if (event.type == SDL_JOYHATMOTION && evdevPad.fd < 0 && !isManagedController[event.jhat.which]) {
                Uint8 hv = event.jhat.value;
                if (hv & SDL_HAT_UP) handlePadBtn(SDL_CONTROLLER_BUTTON_DPAD_UP, true);
                else if (hv & SDL_HAT_DOWN) handlePadBtn(SDL_CONTROLLER_BUTTON_DPAD_DOWN, true);
                else if (hv & SDL_HAT_LEFT) handlePadBtn(SDL_CONTROLLER_BUTTON_DPAD_LEFT, true);
                else if (hv & SDL_HAT_RIGHT) handlePadBtn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT, true);
            }
        }

        // Demand-driven independent KMSDRM dual-panel pacing:
        // Top screen (video / scrolling / cursor) and Bottom screen (keyboard / menus) render & swap independently!
        if (app.clearedToastUntil > 0 && now >= app.clearedToastUntil) {
            app.clearedToastUntil = 0;
            app.markBottomDirty(2);
        }
        static bool prevToastActive = false;
        static bool prevVolActive = false;
        bool toastActive = (now < app.topToastUntil);
        bool volActive = (now < app.volHudUntil);
        if (toastActive != prevToastActive || volActive != prevVolActive) {
            prevToastActive = toastActive;
            prevVolActive = volActive;
            app.markTopDirty(3);
        }

        if (app.cursorVisible && app.cursorLastMoveMs > 0 && (now - app.cursorLastMoveMs > 4500)) {
            app.cursorVisible = false;
        }
        static int prevActiveTabId = -1;
        static bool prevShowStartPage = false;
        static bool prevShowWelcome = false;
        static bool prevTopSettings = false;
        static bool prevCursorVis = false;
        static int prevCursorPx = -1;
        static int prevCursorPy = -1;

        bool topShowingDualUi = app.showWelcome || app.showWhatsNew || (!app.cinemaMode && app.mode == DeckMode::Settings);
        int curPx = static_cast<int>(app.cursorX);
        int curPy = static_cast<int>(app.cursorY);
        if (curTab->id != prevActiveTabId ||
            curTab->showStartPage != prevShowStartPage ||
            app.showWelcome != prevShowWelcome ||
            topShowingDualUi != prevTopSettings ||
            app.cursorVisible != prevCursorVis ||
            (app.cursorVisible && (curPx != prevCursorPx || curPy != prevCursorPy))) {
            prevActiveTabId = curTab->id;
            prevShowStartPage = curTab->showStartPage;
            prevShowWelcome = app.showWelcome;
            prevTopSettings = topShowingDualUi;
            prevCursorVis = app.cursorVisible;
            prevCursorPx = curPx;
            prevCursorPy = curPy;
            app.markTopDirty(2);
        }

        const bool bottomTouchHeld = io.MouseDown[0] || ImGui::IsMouseReleased(0);
        bool hasPendingUploads = app.avatarReadyToUpload || app.appIconReadyToUpload;
        if (!hasPendingUploads) {
            for (const auto& kv : app.favicons) {
                if (kv.second.readyToUpload) { hasPendingUploads = true; break; }
            }
        }
        bool hasNewWebFrame = !curTab->is_hibernated && (curTab->texDirty || curTab->eglImgDirty);
        if (app.cap30Fps && !hasNewWebFrame && !bottomTouchHeld && (now - lastRenderMs < 32u)) {
            SDL_Delay(4);
            continue;
        }
        uint32_t animStepMs = app.cap30Fps ? 33u : 16u;
        bool startPageAnimDue = (curTab->showStartPage &&
                                 (curTab->startPageLoading || (now - app.startFocusChangeMs <= 220u)) &&
                                 (now - lastRenderMs >= animStepMs));
        bool welcomeAnimDue = (app.showWelcome && ((now - app.welcomeStepStartMs <= 340u) || (now - lastRenderMs >= animStepMs)));

        bool bottomNeedsRedraw = !app.cinemaMode &&
                                 (bottomTouchHeld || (app.bottomDirtyFrames > 0) || app.themeDirty ||
                                  hasPendingUploads || welcomeAnimDue);
        bool topNeedsRedraw = hasNewWebFrame || (app.topDirtyFrames > 0) || app.themeDirty ||
                              toastActive || volActive || startPageAnimDue || welcomeAnimDue ||
                              (topShowingDualUi && bottomNeedsRedraw) ||
                              (curTab->showStartPage && (hasPendingUploads || app.bottomDirtyFrames > 0));

        if (!topNeedsRedraw && !bottomNeedsRedraw) {
            for (WebTab* t : app.tabs) {
                if (t->needsFrameComplete) {
                    if (t->dmabufPool) {
                        t->needsFrameComplete = false;
                        wpe_view_backend_dmabuf_pool_fdo_dispatch_frame_complete(t->dmabufPool);
                    } else if (t->exportable) {
                        t->needsFrameComplete = false;
                        wpe_view_backend_exportable_fdo_dispatch_frame_complete(t->exportable);
                    }
                }
            }
            SDL_Delay(3);
            continue;
        }
        uint32_t prevRenderMs = lastRenderMs;
        lastRenderMs = now;
        float dtSecRender = (prevRenderMs > 0 && now > prevRenderMs)
                                ? std::clamp((now - prevRenderMs) / 1000.0f, 0.001f, 0.1f)
                                : (1.0f / 60.0f);
        if (hasNewWebFrame) {
            // Keep CPU/GPU boosted during active video streams (> ~8 fps) or scrolling, without locking clocks on static pages!
            static uint32_t s_frameWinStartMs = 0;
            static int s_frameWinCnt = 0;
            if (now - s_frameWinStartMs >= 500u) {
                s_frameWinStartMs = now;
                s_frameWinCnt = 0;
            }
            if (++s_frameWinCnt >= 4) {
                app.cpuBoost.touchBoost(now, 1400);
            }
        }

        if (hasPendingUploads) {
            SDL_GL_MakeCurrent(window, gl_context);
            app.uploadPendingFavicons();
        }

        // Apply any queued theme/accent change cleanly outside ImGui PushStyleColor scopes!
        if (app.themeDirty) {
            ImGui::SetCurrentContext(imguiCtxBottom);
            ApplyBananaTheme(app.theme, app.accentIdx);
            if (imguiCtxTop) {
                ImGui::SetCurrentContext(imguiCtxTop);
                ApplyBananaTheme(app.theme, app.accentIdx);
                ImGui::SetCurrentContext(imguiCtxBottom);
            }
            app.themeDirty = false;
            app.markBottomDirty(3);
            app.markTopDirty(2);
            bottomNeedsRedraw = !app.cinemaMode;
            topNeedsRedraw = true;
        }

        auto releaseRetiredAndCompleteWpe = [&]() {
            for (WebTab* t : app.tabs) {
                struct wpe_dmabuf_pool_entry* retiredEntry = nullptr;
                struct wpe_view_backend_dmabuf_pool_fdo* pool = nullptr;
                uint64_t retiredGen = 0;
                {
                    std::lock_guard<std::mutex> lk(g_dmabufMtx);
                    if (t->retiredDmabufEntry && t->dmabufPool) {
                        retiredEntry = t->retiredDmabufEntry;
                        pool = t->dmabufPool;
                        retiredGen = t->generation;
                        t->retiredDmabufEntry = nullptr;
                    }
                }
                if (retiredEntry && pool) {
                    SafeReleaseDmabufEntry(pool, retiredEntry, retiredGen);
                }
                if (t->retiredEglImg && t->exportable) {
                    wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(t->exportable, t->retiredEglImg);
                    t->retiredEglImg = nullptr;
                }
                if (t->needsFrameComplete) {
                    if (t->dmabufPool) {
                        t->needsFrameComplete = false;
                        wpe_view_backend_dmabuf_pool_fdo_dispatch_frame_complete(t->dmabufPool);
                    } else if (t->exportable) {
                        t->needsFrameComplete = false;
                        wpe_view_backend_exportable_fdo_dispatch_frame_complete(t->exportable);
                    }
                }
            }
        };

        if (g_dualWindows && windowBottom && imguiCtxTop) {
            SDL_Window* webWin = app.swapScreens ? windowBottom : window;
            SDL_GLContext webCtx = app.swapScreens ? gl_contextBottom : gl_context;
            SDL_Window* uiWin = app.swapScreens ? window : windowBottom;
            SDL_GLContext uiCtx = app.swapScreens ? gl_context : gl_contextBottom;

            // 1. Web Panel (top by default, or bottom when swapScreens=true)
            if (topNeedsRedraw) {
                SDL_GL_MakeCurrent(webWin, webCtx);
                SDL_GL_SetSwapInterval(1);
                ImGui::SetCurrentContext(imguiCtxTop);
                ImGuiIO& topIo = ImGui::GetIO();
                topIo.DisplaySize = ImVec2(static_cast<float>(g_panelW), static_cast<float>(g_panelH));
                topIo.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
                topIo.DeltaTime = dtSecRender;

                ImGui_ImplOpenGL3_NewFrame();
                ImGui::NewFrame();
                DrawTopScreen(app);
                ImGui::Render();

                glViewport(0, 0, g_panelW, g_panelH);
                glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                SDL_GL_SwapWindow(webWin);

                // Strictly release previous DMA-BUF / EGLImage & signal frame_complete AFTER SwapWindow!
                releaseRetiredAndCompleteWpe();
                if (app.topDirtyFrames > 0) app.topDirtyFrames--;
                ImGui::SetCurrentContext(imguiCtxBottom);
            } else {
                releaseRetiredAndCompleteWpe();
            }

            // 2. UI Panel (bottom by default, or top when swapScreens=true)
            if (bottomNeedsRedraw) {
                SDL_GL_MakeCurrent(uiWin, uiCtx);
                // Avoid double-VSync wait (30 FPS drop) when both panels swap in the same tick
                SDL_GL_SetSwapInterval(topNeedsRedraw ? 0 : 1);
                ImGui::SetCurrentContext(imguiCtxBottom);

                ImGui_ImplOpenGL3_NewFrame();
                ImGui_ImplSDL2_NewFrame();
                ImGui::NewFrame();
                DrawBottomScreen(app);
                ImGui::Render();

                glViewport(0, 0, g_panelW, g_panelH);
                glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                SDL_GL_SwapWindow(uiWin);

                if (app.bottomDirtyFrames > 0) app.bottomDirtyFrames--;
                SDL_GL_MakeCurrent(window, gl_context);
            }
        } else {
            // Single-window side-by-side fallback
            SDL_GL_MakeCurrent(window, gl_context);
            int winW = g_totalW, winH = g_panelH;
            SDL_GetWindowSize(window, &winW, &winH);

            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplSDL2_NewFrame();
            ImGui::NewFrame();

            DrawTopScreen(app);
            if (!app.cinemaMode) {
                DrawBottomScreen(app);
            }

            ImGui::Render();
            glViewport(0, 0, winW, winH);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            SDL_GL_SwapWindow(window);

            releaseRetiredAndCompleteWpe();
            if (app.topDirtyFrames > 0) app.topDirtyFrames--;
            if (app.bottomDirtyFrames > 0) app.bottomDirtyFrames--;
        }
    }

    app.volMon.close();
    ClearStateLock();
    app.cpuBoost.restore();
    RestoreAllBacklights();
    app.flushPendingDiskWrites();

    for (auto& td : touchDevs) {
        if (td.fd >= 0) ::close(td.fd);
    }
    if (evdevPad.fd >= 0) ::close(evdevPad.fd);
    for (SDL_GameController* pad : pads) {
        if (pad) SDL_GameControllerClose(pad);
    }
    for (SDL_Joystick* joy : rawJoys) {
        if (joy) SDL_JoystickClose(joy);
    }

    if (app.soupSession) soup_session_abort(app.soupSession);
    SDL_GL_MakeCurrent(window, gl_context);

    for (WebTab* t : app.tabs) {
        app.teardownTabView(t);
        {
            std::lock_guard<std::mutex> lk(g_dmabufMtx);
            g_liveTabs.erase(t);
        }
        if (t->texId) glDeleteTextures(1, &t->texId);
        delete t;
    }

    for (int i = 0; i < 15; ++i) {
        g_main_context_iteration(nullptr, FALSE);
        usleep(10000);
    }

    for (auto& kv : app.favicons) {
        if (kv.second.texId) glDeleteTextures(1, &kv.second.texId);
    }
    if (app.avatarTexId) glDeleteTextures(1, &app.avatarTexId);
    if (app.appIconTex) glDeleteTextures(1, &app.appIconTex);
    app.downloads.clear();

    if (app.pendingPermReq) {
        webkit_permission_request_deny(app.pendingPermReq);
        g_object_unref(app.pendingPermReq);
        app.pendingPermReq = nullptr;
    }
    if (app.adBlockFilter) webkit_user_content_filter_unref(app.adBlockFilter);
    if (app.lowRamFilter) webkit_user_content_filter_unref(app.lowRamFilter);
    if (app.lowRamMediaScript) webkit_user_script_unref(app.lowRamMediaScript);
    if (app.baseUxStyle) webkit_user_style_sheet_unref(app.baseUxStyle);
    if (app.globalPerfStyle) webkit_user_style_sheet_unref(app.globalPerfStyle);
    if (app.baseUxScript) webkit_user_script_unref(app.baseUxScript);
    if (app.liteModeStyle) webkit_user_style_sheet_unref(app.liteModeStyle);
    if (app.imageOptScript) webkit_user_script_unref(app.imageOptScript);
    if (app.avatarScript) webkit_user_script_unref(app.avatarScript);
    if (app.ytQualityScript480) webkit_user_script_unref(app.ytQualityScript480);
    if (app.ytQualityScript360) webkit_user_script_unref(app.ytQualityScript360);
    if (app.adBlockStyle) webkit_user_style_sheet_unref(app.adBlockStyle);
    if (app.adBlockScript) webkit_user_script_unref(app.adBlockScript);
    if (app.filterStore) g_object_unref(app.filterStore);
    if (app.contentManager) g_object_unref(app.contentManager);
    if (app.soupSession) g_object_unref(app.soupSession);
    if (app.webContext) g_object_unref(app.webContext);
    if (app.networkSession) g_object_unref(app.networkSession);

    if (imguiCtxTop) {
        SDL_GL_MakeCurrent(window, gl_context);
        ImGui::SetCurrentContext(imguiCtxTop);
        ImGui_ImplOpenGL3_Shutdown();
        ImGui::DestroyContext(imguiCtxTop);
    }
    ImGui::SetCurrentContext(imguiCtxBottom);
    if (g_dualWindows && windowBottom) {
        SDL_GL_MakeCurrent(windowBottom, gl_contextBottom);
    }
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext(imguiCtxBottom);
    if (gl_contextBottom && gl_contextBottom != gl_context) {
        SDL_GL_DeleteContext(gl_contextBottom);
    }
    SDL_GL_DeleteContext(gl_context);
    if (windowBottom) SDL_DestroyWindow(windowBottom);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
