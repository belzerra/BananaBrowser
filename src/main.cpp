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
#include <wayland-server.h>
#include <libsoup/soup.h>
#include <gdk-pixbuf/gdk-pixbuf.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <dlfcn.h>
#include <fcntl.h>
#include <linux/input.h>
#include <malloc.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

constexpr const char* kAppVersion = "0.0.2";

// Dynamic dual-panel geometry (auto-adapts to RG DS 640x480 and RG DS+ higher 4:3 panels)
int g_panelW = 640;
int g_panelH = 480;
int g_webW = 640;
int g_webH = 480;
int g_totalW = 1280;
float g_uiScale = 1.0f;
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
  {"trigger":{"url-filter":".*youtube\\.com/pagead/.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*youtube\\.com/api/stats/ads.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*youtube\\.com/ptracking.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*youtube\\.com/get_midroll_.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*youtube\\.com/youtubei/v1/log_event.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*youtube\\.com/api/stats/qoe.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*play\\.google\\.com/log.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*discord\\.com/api/v[0-9]+/science.*"},"action":{"type":"block"}},
  {"trigger":{"url-filter":".*discordapp\\.com/api/v[0-9]+/science.*"},"action":{"type":"block"}}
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
          if (isFinite(v.duration) && v.duration > 0 && v.currentTime < v.duration - 0.2) {
            v.currentTime = v.duration;
          }
        }
      } else if (v && window.__bananaAdMuted) {
        window.__bananaAdMuted = false;
        v.muted = false;
        if (v.volume === 0) v.volume = 1;
      }
    }, 450);
  }
})();
)JS";

// Optional Performance / Lite Mode CSS (safe for React/Discord: no universal '*' or animation-duration overrides!)
constexpr const char* kLiteModeCss = R"CSS(
  html, body {
    scroll-behavior: auto !important;
  }
  div, section, article, aside, nav, header, footer {
    backdrop-filter: none !important;
    -webkit-backdrop-filter: none !important;
    box-shadow: none !important;
    text-shadow: none !important;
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

// Lightweight 4K Image Resolution Limiter (zero CPU canvas re-encoding! Only lazy-load + srcset/CDN downsizing)
constexpr const char* kImageOptJs = R"JS(
(function() {
  var h = location.hostname || '';
  if (h.indexOf('cloudflare.com') !== -1 || h.indexOf('challenges.') !== -1) return;
  if (window.__bananaImgOptInstalled) return;
  window.__bananaImgOptInstalled = true;
  var MAX_W = 400; // Minimum-memory image tier (screen is only 640x480)

  function trimSrcset(img) {
    if (!img.srcset || img.__bSrcsetDone) return;
    img.__bSrcsetDone = true;
    var parts = img.srcset.split(',').map(function(s) { return s.trim(); }).filter(Boolean);
    var small = parts.filter(function(p) {
      var m = p.match(/\s+(\d+)w$/);
      return !m || parseInt(m[1], 10) <= MAX_W;
    });
    if (small.length === 0) {
      // Every candidate is larger than MAX_W: keep only the smallest one instead of decoding a huge bitmap
      var best = null, bestW = 1e9;
      for (var i = 0; i < parts.length; i++) {
        var mm = parts[i].match(/\s+(\d+)w$/);
        if (mm) {
          var w = parseInt(mm[1], 10);
          if (w < bestW) { bestW = w; best = parts[i]; }
        }
      }
      if (best && parts.length > 1) img.srcset = best;
    } else if (small.length < parts.length) {
      img.srcset = small.join(', ');
    }
  }

  function trimCdnUrl(img) {
    if (!img.src || img.__bUrlDone) return;
    img.__bUrlDone = true;
    var s = img.src;
    if (s.indexOf('i.ytimg.com/') !== -1 && (s.indexOf('maxresdefault') !== -1 || s.indexOf('/sddefault') !== -1)) {
      img.src = s.replace('maxresdefault', 'hqdefault').replace('/sddefault', '/hqdefault');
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
    }
  }

  function processImg(img) {
    if (!img || img.tagName !== 'IMG') return;
    if (!img.loading) img.loading = 'lazy';
    img.decoding = 'async';
    trimSrcset(img);
    trimCdnUrl(img);
  }

  function scanNode(node) {
    if (!node || node.nodeType !== 1) return;
    if (node.tagName === 'IMG') {
      processImg(node);
    } else if (node.getElementsByTagName) {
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
  // Defer MutationObserver until after initial page boot so React/YouTube startup has zero observer overhead
  if (document.readyState === 'complete') {
    setTimeout(startObserver, 900);
  } else {
    window.addEventListener('load', function() { setTimeout(startObserver, 400); }, { once: true });
  }
})();
)JS";

// Rock-solid Banana Viewport Fullscreen CSS (fills 100vw x 100vh without triggering flaky WPE native fullscreen / GStreamer stalls!)
constexpr const char* kBaseUxCss = R"CSS(
  html, body, video, #player, .html5-video-player { touch-action: manipulation; }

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
  }

  function onFsChange() {
    var nativeFs = !!(document.fullscreenElement || document.webkitFullscreenElement);
    if (nativeFs) window.__bananaFsFlag = true;
    else if (!document.documentElement.classList.contains('banana-fs-active')) window.__bananaFsFlag = false;
    applyVideoTransform();
    notifyHostFs(isFsNow());
  }
  document.addEventListener('fullscreenchange', onFsChange, true);
  document.addEventListener('webkitfullscreenchange', onFsChange, true);
  window.addEventListener('resize', applyVideoTransform, true);
  document.addEventListener('loadedmetadata', applyVideoTransform, true);
  document.addEventListener('playing', applyVideoTransform, true);
  setInterval(function() {
    if (isFsNow()) applyVideoTransform();
  }, 800);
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
enum class Lang { PtBr = 0, En = 1 };

enum class ThemeMode {
    ZenDark = 0,
    PureBlack = 1,
    ZenLight = 2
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
    About = 5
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
    if (l == Lang::PtBr) {
        switch (a) {
            case VideoAspect::Fit:      return "Original (Fit)";
            case VideoAspect::Zoom14_9: return "Zoom 14:9";
            case VideoAspect::Crop:     return "Preencher (Crop)";
            case VideoAspect::Stretch:  return "Esticar (Stretch)";
        }
    } else {
        switch (a) {
            case VideoAspect::Fit:      return "Original (Fit)";
            case VideoAspect::Zoom14_9: return "Zoom 14:9";
            case VideoAspect::Crop:     return "Fill (Crop)";
            case VideoAspect::Stretch:  return "Stretch (Fill)";
        }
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
    const char* themeZenDark;
    const char* themePureBlack;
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
    "Escuro Zen",
    "Preto Puro",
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
    "Zen Dark",
    "Pure Black",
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

const UiStrings& S(Lang l) { return (l == Lang::PtBr) ? kStrPt : kStrEn; }

struct AccentOption {
    const char* namePt;
    const char* nameEn;
    ImVec4 color;
    ImVec4 colorSoft; // secondary gradient color for Zen-style active highlight
    ImVec4 textOnAccent;
};

const AccentOption kAccents[] = {
    {"Banana",   "Banana",  ImVec4(0.941f, 0.706f, 0.161f, 1.0f), ImVec4(1.00f, 0.81f, 0.36f, 1.0f), ImVec4(0.09f, 0.09f, 0.11f, 1.0f)},
    {"Verde",    "Green",   ImVec4(0.180f, 0.482f, 0.212f, 1.0f), ImVec4(0.32f, 0.66f, 0.35f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Azul",     "Blue",    ImVec4(0.290f, 0.624f, 0.878f, 1.0f), ImVec4(0.49f, 0.75f, 0.95f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Ciano",    "Cyan",    ImVec4(0.078f, 0.588f, 0.659f, 1.0f), ImVec4(0.20f, 0.72f, 0.78f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Roxo",     "Purple",  ImVec4(0.545f, 0.384f, 0.851f, 1.0f), ImVec4(0.70f, 0.56f, 0.94f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Rosa",     "Pink",    ImVec4(0.875f, 0.353f, 0.584f, 1.0f), ImVec4(0.95f, 0.54f, 0.72f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Laranja",  "Orange",  ImVec4(0.910f, 0.424f, 0.122f, 1.0f), ImVec4(0.97f, 0.58f, 0.28f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Vermelho", "Red",     ImVec4(0.863f, 0.259f, 0.282f, 1.0f), ImVec4(0.95f, 0.46f, 0.46f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)}
};
constexpr int kAccentCount = static_cast<int>(sizeof(kAccents) / sizeof(kAccents[0]));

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

void SetBottomBacklightPower(bool on) {
    // On RG DS DTB: backlight0 is bottom screen (DSI-1), backlight1 is top screen (DSI-2)
    std::ofstream f("/sys/class/backlight/backlight0/bl_power");
    if (f) f << (on ? "0\n" : "4\n");
}

// Temporary CPU boost during active page loads (restores original governor automatically on settle or after 12s cap!)
struct CpuBoostController {
    std::string govPath;
    std::string savedGov;
    bool active = false;
    bool wasLoading = false;
    uint32_t loadStartedMs = 0;
    uint32_t boostUntilMs = 0;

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
                std::fprintf(stderr, "[cpu] Detected cpufreq governor '%s' at %s\n", savedGov.c_str(), govPath.c_str());
                return;
            }
        }
    }

    void writeGov(const std::string& gov) {
        if (govPath.empty() || gov.empty()) return;
        std::ofstream out(govPath);
        if (out) out << gov << "\n";
    }

    void touchBoost(uint32_t nowMs) {
        if (govPath.empty() || savedGov == "performance") return;
        boostUntilMs = std::max(boostUntilMs, nowMs + 2500);
        if (!active) {
            writeGov("performance");
            active = true;
        }
    }

    void update(bool isLoading, uint32_t nowMs) {
        if (govPath.empty() || savedGov == "performance") return;
        if (isLoading && !wasLoading) {
            loadStartedMs = nowMs;
        }
        wasLoading = isLoading;

        if (isLoading) {
            // Boost during page load, capped at 12 seconds max per load so a slow/stalled request never drains battery
            if (nowMs - loadStartedMs < 12000) {
                boostUntilMs = nowMs + 1500; // 1.5s tail for post-load JS hydration
                if (!active) {
                    writeGov("performance");
                    active = true;
                }
            } else if (active) {
                writeGov(savedGov);
                active = false;
            }
        } else if (active && nowMs >= boostUntilMs) {
            writeGov(savedGov);
            active = false;
        }
    }

    void restore() {
        if (active) {
            writeGov(savedGov);
            active = false;
        }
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

    void poll(uint32_t nowMs, bool sim1Gb = false) {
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

        // 4. RAM used (MB & %) from /proc/meminfo (+ cached 3s browser process-tree RSS in 1 GB RG DS+ mode)
        {
            if (sim1Gb) {
                if (browserRamMb == 0 || lastRssPollMs == 0 || (nowMs - lastRssPollMs >= 3000)) {
                    lastRssPollMs = nowMs;
                    browserRamMb = ReadBrowserRssMb();
                }
                ramUsedMb = browserRamMb;
                ramPct = std::clamp((browserRamMb * 100) / 700, 0, 100);
            } else {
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
    if (l == Lang::PtBr) {
        if (h >= 5 && h < 12) return "Bom dia";
        if (h >= 12 && h < 18) return "Boa tarde";
        return "Boa noite";
    } else {
        if (h >= 5 && h < 12) return "Good morning";
        if (h >= 12 && h < 18) return "Good afternoon";
        return "Good evening";
    }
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

static bool TestBit(const unsigned long* array, int bit) {
    return (array[bit / (8 * sizeof(unsigned long))] >> (bit % (8 * sizeof(unsigned long)))) & 1UL;
}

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
                if (td.isTopPanel) {
                    float px = nx * static_cast<float>(g_panelW);
                    float py = ny * static_cast<float>(g_panelH);
                    DispatchTopTouch(app, px, py, td.down, td.prevDown);
                    td.prevDown = td.down;
                } else {
                    bool prevDown = td.prevDown;
                    td.prevDown = td.down;
                    if (WakeCinemaModeIfActive(app, td.down, prevDown)) continue;
                    MarkBottomDirty(app, 8);
                    float px = static_cast<float>(g_panelW) + nx * static_cast<float>(g_panelW);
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
        if (!td.isTopPanel && td.down) {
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
    Accents
};

struct Bookmark {
    std::string title;
    std::string url;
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
    bool hibernated = false;
    uint32_t lastActiveMs = 0;
    bool showStartPage = false;
    bool startPageLoading = false;
    uint32_t startPageNavStartMs = 0;
    uint32_t startPageFinishAtMs = 0;
    int crashCount = 0;
    uint32_t lastCrashMs = 0;

    struct wpe_view_backend_exportable_fdo* exportable = nullptr;
    struct wpe_view_backend* wpeBackend = nullptr;
    WebKitWebView* webView = nullptr;

    GLuint texId = 0;
    std::vector<uint32_t> rgbaBuf;
    bool texDirty = false;
    int framesReceived = 0;

    struct wpe_fdo_egl_exported_image* currentEglImg = nullptr;
    struct wpe_fdo_egl_exported_image* pendingEglImg = nullptr;
    bool eglImgDirty = false;
    bool needsFrameComplete = false;
};

static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC g_glEGLImageTargetTexture2DOES = nullptr;
static bool g_hasBgraExt = false;

static void OnExportFdoEglImage(void* data, struct wpe_fdo_egl_exported_image* image) {
    auto* tab = static_cast<WebTab*>(data);
    if (tab->pendingEglImg) {
        wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(tab->exportable, tab->pendingEglImg);
    }
    tab->pendingEglImg = image;
    tab->eglImgDirty = true;
    tab->needsFrameComplete = true; // paced to VSync after SDL_GL_SwapWindow!
    tab->framesReceived++;
    if (tab->framesReceived == 1) {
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
            tab->framesReceived++;
            if (tab->framesReceived == 1) {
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
    WebKitUserScript* baseUxScript = nullptr;
    WebKitUserStyleSheet* liteModeStyle = nullptr;
    WebKitUserScript* imageOptScript = nullptr;
    WebKitUserScript* avatarScript = nullptr;
    WebKitUserScript* ytQualityScript480 = nullptr;
    WebKitUserScript* ytQualityScript360 = nullptr;
    WebKitUserStyleSheet* adBlockStyle = nullptr;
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
    bool trackpadMode = false;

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
    ThemeMode theme = ThemeMode::ZenLight;
    int accentIdx = 1;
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

    bool isFullscreen = false;
    bool cinemaMode = false;
    bool cinemaWakeSwallow = false;
    int bottomAutoOffSec = 0; // 0 = Never, 15, 30, 60
    bool doubleTapWake = false;
    bool showPerfMonitor = true;
    bool limitRam1Gb = false;
    bool renderRes384 = false; // Independent render scale option: false = 480p (640x480), true = 384p (512x384)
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
    bool useEgl = false;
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

    // Bottom Screen GPU Texture Cache: skips 60Hz Liquid Glass ImGui redraw while bottom panel is static!
    GLuint bottomCacheTex = 0;
    bool bottomCacheValid = false;
    int bottomDirtyFrames = 4;

    void markBottomDirty(int frames = 3) {
        if (frames > bottomDirtyFrames) bottomDirtyFrames = frames;
    }

    bool isDarkUi() const { return theme != ThemeMode::ZenLight; }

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
            showTopToast((lang == Lang::PtBr) ? "Microfone permitido" : "Microphone allowed", 1800);
        } else {
            webkit_permission_request_deny(pendingPermReq);
            showTopToast((lang == Lang::PtBr) ? "Microfone negado" : "Microphone denied", 1800);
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
                if (t->hibernated || !t->webView) {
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
            } else if (t->wpeBackend) {
                wpe_view_backend_remove_activity_state(
                    t->wpeBackend,
                    wpe_view_activity_state_visible | wpe_view_activity_state_focused
                );
            }
        }
    }

    void hibernateTab(WebTab* t) {
        if (!t || t->hibernated || !t->webView) return;
        if (t->pendingEglImg) {
            wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(t->exportable, t->pendingEglImg);
            t->pendingEglImg = nullptr;
        }
        if (t->currentEglImg) {
            wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(t->exportable, t->currentEglImg);
            t->currentEglImg = nullptr;
        }
        g_object_unref(t->webView);
        t->webView = nullptr;
        t->wpeBackend = nullptr;
        t->exportable = nullptr;
        t->eglImgDirty = false;
        t->texDirty = false;
        t->needsFrameComplete = false;
        t->loading = false;
        t->hibernated = true;
        malloc_trim(0);
        std::fprintf(stderr, "[mem] Hibernated inactive tab #%d (%s)\n", t->id, t->url.c_str());
    }

    void hibernateInactiveTabs(bool immediate = false) {
        const bool lowRam = (totalRamMb <= 1536) || limitRam1Gb;
        int maxActive = lowRam ? 1 : 2;
        uint32_t now = SDL_GetTicks();
        // Count live non-hibernated tabs
        std::vector<WebTab*> bgLive;
        for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
            if (i == activeTabIdx) continue;
            if (tabs[i]->webView && !tabs[i]->hibernated) {
                bgLive.push_back(tabs[i]);
            }
        }
        if (static_cast<int>(bgLive.size()) + 1 <= maxActive) return;
        std::sort(bgLive.begin(), bgLive.end(), [](const WebTab* a, const WebTab* b) {
            return a->lastActiveMs < b->lastActiveMs;
        });
        int toHibernate = static_cast<int>(bgLive.size()) + 1 - maxActive;
        uint32_t graceMs = immediate ? 0u : (lowRam ? 15000u : 45000u);
        for (int i = 0; i < toHibernate; ++i) {
            if (immediate || (now - bgLive[i]->lastActiveMs >= graceMs)) {
                hibernateTab(bgLive[i]);
            }
        }
    }

    void setCinemaMode(bool on) {
        if (cinemaMode == on) return;
        cinemaMode = on;
        SetBottomBacklightPower(!on);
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
        webkit_web_context_set_preferred_languages(webContext, (lang == Lang::PtBr) ? langsPt : langsEn);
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
        if (t && t->webView && !t->hibernated) {
            EvalJs(t->webView, "document.querySelectorAll('video,audio').forEach(function(m){try{if(!m.paused)m.pause();}catch(e){}});");
        }
    }

    void switchTabTo(int newIdx) {
        if (tabs.empty()) return;
        int n = static_cast<int>(tabs.size());
        int wrapped = ((newIdx % n) + n) % n;
        if (wrapped == activeTabIdx) return;
        pauseMediaInTab(currentTab());
        resetFullscreenOnContextSwitch();
        activeTabIdx = wrapped;
        editingProfileName = false;
        syncUrlBuf();
        updateTabActivityStates();
        if ((totalRamMb <= 1536) || limitRam1Gb) hibernateInactiveTabs(true);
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
            applyVideoAspectToView(t->webView);
        }
    }

    void cycleVideoAspect() {
        int next = (static_cast<int>(videoAspect) + 1) % 4;
        videoAspect = static_cast<VideoAspect>(next);
        saveSettings();
        applyVideoAspectToAllTabs();
        std::string prefix = (lang == Lang::PtBr) ? "Proporção: " : "Aspect: ";
        showTopToast(prefix + VideoAspectLabel(videoAspect, lang));
    }

    void applySettingsToTab(WebTab* t) {
        if (!t || !t->webView) return;
        const bool lowRam = (totalRamMb <= 1536) || limitRam1Gb;
        WebKitSettings* ws = webkit_web_view_get_settings(t->webView);
        webkit_settings_set_user_agent(ws, mobileMode ? kMobileUserAgent : kDesktopUserAgent);
        webkit_settings_set_enable_mediasource(ws, TRUE);
        webkit_settings_set_enable_webaudio(ws, TRUE);
        webkit_settings_set_enable_webgl(ws, lowRam ? FALSE : TRUE);
        webkit_settings_set_enable_media(ws, TRUE);
        webkit_settings_set_enable_media_capabilities(ws, TRUE);
        webkit_settings_set_enable_media_stream(ws, TRUE);
        webkit_settings_set_enable_fullscreen(ws, TRUE);
        webkit_settings_set_media_playback_requires_user_gesture(ws, FALSE);
        webkit_settings_set_media_playback_allows_inline(ws, TRUE);
        webkit_settings_set_enable_page_cache(ws, lowRam ? FALSE : TRUE);
        webkit_settings_set_enable_smooth_scrolling(ws, FALSE);
        webkit_settings_set_enable_write_console_messages_to_stdout(ws, hasGl ? FALSE : TRUE);
        webkit_web_view_set_zoom_level(t->webView, t->zoomPct / 100.0);
        applyVideoAspectToView(t->webView);
    }

    void applyAdBlockState() {
        if (!contentManager) return;
        const bool lowRam = (totalRamMb <= 1536) || limitRam1Gb;
        webkit_user_content_manager_remove_all_filters(contentManager);
        webkit_user_content_manager_remove_all_style_sheets(contentManager);
        webkit_user_content_manager_remove_all_scripts(contentManager);

        // Always keep Fullscreen/Aspect UX helpers + Google Avatar sync (restricted by allow_list!)
        if (baseUxStyle) webkit_user_content_manager_add_style_sheet(contentManager, baseUxStyle);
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
            if (adBlockScript) webkit_user_content_manager_add_script(contentManager, adBlockScript);
        }
        if (lowRam && lowRamFilter) {
            webkit_user_content_manager_add_filter(contentManager, lowRamFilter);
        }
        if (lowRam && lowRamMediaScript) {
            webkit_user_content_manager_add_script(contentManager, lowRamMediaScript);
        }
    }

    WebKitMemoryPressureSettings* createMemoryPressureSettings() const {
        const bool lowRam = (totalRamMb <= 1536) || limitRam1Gb;
        WebKitMemoryPressureSettings* mps = webkit_memory_pressure_settings_new();
        unsigned int limitMb = lowRam ? 360u : 1500u;
        webkit_memory_pressure_settings_set_memory_limit(mps, limitMb);
        webkit_memory_pressure_settings_set_strict_threshold(mps, lowRam ? 0.72 : 0.85);
        webkit_memory_pressure_settings_set_conservative_threshold(mps, lowRam ? 0.42 : 0.65);
        webkit_memory_pressure_settings_set_kill_threshold(mps, 0.0);
        webkit_memory_pressure_settings_set_poll_interval(mps, lowRam ? 2.0 : 10.0);
        return mps;
    }

    void configureWebKitMemoryPressure() {
        const bool lowRam = (totalRamMb <= 1536) || limitRam1Gb;
        // On 1 GB RG DS+: force system malloc, disable FTL+DFG+WASM+DMABuf, cap JSC heap to 320 MB & poll MemoryPressure every 2s
        if (lowRam) {
            setenv("BANANA_LOW_RAM", "1", 1);
            setenv("Malloc", "1", 1);
            setenv("G_SLICE", "always-malloc", 1);
            setenv("MALLOC_MMAP_THRESHOLD_", "131072", 1);
            setenv("MALLOC_MMAP_MAX_", "65536", 1);
            setenv("JSC_forceRAMSize", "335544320", 1);
            setenv("JSC_useJIT", "0", 1);
            setenv("JSC_useFTLJIT", "0", 1);
            setenv("JSC_useDFGJIT", "0", 1);
            setenv("JSC_numberOfDFGCompilerThreads", "0", 1);
            setenv("JSC_numberOfFTLCompilerThreads", "0", 1);
            setenv("JSC_smallHeapRAMFraction", "0.10", 1);
            setenv("JSC_mediumHeapRAMFraction", "0.18", 1);
            setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
            setenv("MESA_GLSL_CACHE_DISABLE", "true", 1);
            setenv("WEBKIT_DISABLE_DMABUF_RENDERER", "1", 1);
        } else {
            unsetenv("BANANA_LOW_RAM");
            unsetenv("Malloc");
            unsetenv("G_SLICE");
            unsetenv("MALLOC_MMAP_THRESHOLD_");
            unsetenv("MALLOC_MMAP_MAX_");
            unsetenv("JSC_forceRAMSize");
            unsetenv("JSC_useJIT");
            unsetenv("JSC_useFTLJIT");
            unsetenv("JSC_useDFGJIT");
            unsetenv("JSC_numberOfDFGCompilerThreads");
            unsetenv("JSC_numberOfFTLCompilerThreads");
            unsetenv("JSC_smallHeapRAMFraction");
            unsetenv("JSC_mediumHeapRAMFraction");
            unsetenv("MESA_SHADER_CACHE_DISABLE");
            unsetenv("MESA_GLSL_CACHE_DISABLE");
            unsetenv("WEBKIT_DISABLE_DMABUF_RENDERER");
        }
        unsetenv("JSC_ramSize");
        WebKitMemoryPressureSettings* mps = createMemoryPressureSettings();
        webkit_network_session_set_memory_pressure_settings(mps);
        webkit_memory_pressure_settings_free(mps);
        if (webContext) {
            webkit_web_context_set_cache_model(
                webContext,
                lowRam ? WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER : WEBKIT_CACHE_MODEL_WEB_BROWSER
            );
        }
        std::fprintf(stderr, "[mem] Mode=%s TotalRAM=%zuMB -> WebKit limit=%uMB (poll=%.0fs)\n",
                     lowRam ? "1GB-RGDS+" : "3GB-RGDS", totalRamMb, lowRam ? 360u : 1500u, lowRam ? 2.0 : 10.0);
    }

    void applyRamLimitLive() {
        configureWebKitMemoryPressure();
        applyAdBlockState();
        applySettingsToAllTabs(false);
        hibernateInactiveTabs(true);
        if (dataManager) {
            webkit_website_data_manager_clear(
                dataManager,
                static_cast<WebKitWebsiteDataTypes>(WEBKIT_WEBSITE_DATA_DISK_CACHE | WEBKIT_WEBSITE_DATA_MEMORY_CACHE),
                0, nullptr, nullptr, nullptr
            );
        }
        // Respawn active WebView so the new WPEWebProcess immediately inherits the updated MemoryPressureSettings!
        if (!tabs.empty()) {
            WebTab* cur = currentTab();
            if (cur && cur->webView && !cur->showStartPage) {
                hibernateTab(cur);
                wakeTab(cur);
                updateTabActivityStates();
            }
        }
    }

    void applySettingsToAllTabs(bool reloadActive) {
        applyWebContextLang();
        for (WebTab* t : tabs) applySettingsToTab(t);
        if (reloadActive && !tabs.empty()) {
            webkit_web_view_reload(currentTab()->webView);
        }
    }

    void runPageJs(const char* js) {
        if (tabs.empty() || !currentTab()->webView) return;
        EvalJs(currentTab()->webView, js);
    }

    void loadSettings() {
        fs::create_directories(dataDir);
        fs::create_directories(favDir);
        // Inherit BananaOS system theme/accent as initial defaults before reading user's browser settings.ini
        {
            std::ifstream bf("/data/banana/settings.conf");
            std::string bl;
            while (std::getline(bf, bl)) {
                if (!bl.empty() && bl.back() == '\r') bl.pop_back();
                if (bl.empty() || bl[0] == '#') continue;
                auto eq = bl.find('=');
                if (eq == std::string::npos) continue;
                std::string bk = bl.substr(0, eq);
                std::string bv = bl.substr(eq + 1);
                while (!bk.empty() && bk.back() == ' ') bk.pop_back();
                while (!bv.empty() && bv.front() == ' ') bv.erase(bv.begin());
                if (bk == "theme") {
                    if (bv.find("light") != std::string::npos || bv.find("turntable") != std::string::npos ||
                        bv.find("paper") != std::string::npos || bv.find("swiss") != std::string::npos) {
                        theme = ThemeMode::ZenLight;
                    } else if (bv.find("dark") != std::string::npos || bv.find("terminal") != std::string::npos ||
                               bv.find("neon") != std::string::npos || bv.find("orbital") != std::string::npos) {
                        theme = ThemeMode::ZenDark;
                    }
                    if (bv.find("turntable") != std::string::npos) accentIdx = 1; // Turntable Green
                } else if (bk == "accent") {
                    if (bv == "yellow") accentIdx = 0;
                    else if (bv == "green") accentIdx = 1;
                    else if (bv == "blue") accentIdx = 2;
                    else if (bv == "purple") accentIdx = 4;
                    else if (bv == "pink") accentIdx = 5;
                    else if (bv == "red") accentIdx = 7;
                }
            }
        }
        std::ifstream f(dataDir + "/settings.ini");
        std::string line;
        bool hasThemeKey = false;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq);
            std::string v = line.substr(eq + 1);
            if (k == "lang") lang = (v == "en") ? Lang::En : Lang::PtBr;
            else if (k == "theme") {
                hasThemeKey = true;
                int tv = std::clamp(std::atoi(v.c_str()), 0, 2);
                theme = static_cast<ThemeMode>(tv);
            } else if (k == "dark" && !hasThemeKey) {
                theme = (v == "0") ? ThemeMode::ZenLight : ThemeMode::ZenDark;
            } else if (k == "accent") {
                accentIdx = std::clamp(std::atoi(v.c_str()), 0, kAccentCount - 1);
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
            } else if (k == "ram_1gb") {
                limitRam1Gb = (v == "1");
            } else if (k == "render_res") {
                renderRes384 = (v == "384");
            } else if (k == "fps30") {
                cap30Fps = (v == "1");
            }
        }
    }

    void saveSettings() {
        fs::create_directories(dataDir);
        std::ofstream f(dataDir + "/settings.ini", std::ios::trunc);
        f << "lang=" << (lang == Lang::En ? "en" : "pt") << "\n";
        f << "theme=" << static_cast<int>(theme) << "\n";
        f << "dark=" << (isDarkUi() ? "1" : "0") << "\n";
        f << "accent=" << accentIdx << "\n";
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
        f << "ram_1gb=" << (limitRam1Gb ? "1" : "0") << "\n";
        f << "render_res=" << (renderRes384 ? "384" : "480") << "\n";
        f << "fps30=" << (cap30Fps ? "1" : "0") << "\n";
    }

    void applyWebRenderResolution(bool respawnActive = true) {
        g_webH = renderRes384 ? 384 : 480;
        g_webW = std::max(320, (g_panelW * g_webH) / std::max(1, g_panelH));
        if (!respawnActive || tabs.empty()) return;
        for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
            if (i != activeTabIdx) hibernateTab(tabs[i]);
        }
        WebTab* cur = currentTab();
        if (cur) {
            if (!useEgl) {
                cur->rgbaBuf.assign(static_cast<size_t>(g_webW) * g_webH, 0xFFFFFFFFu);
                if (hasGl && cur->texId) {
                    GLenum fmt = g_hasBgraExt ? GL_BGRA_EXT : GL_RGBA;
                    glBindTexture(GL_TEXTURE_2D, cur->texId);
                    glTexImage2D(GL_TEXTURE_2D, 0, fmt, g_webW, g_webH, 0, fmt, GL_UNSIGNED_BYTE, cur->rgbaBuf.data());
                    glBindTexture(GL_TEXTURE_2D, 0);
                }
            }
            if (cur->webView) {
                hibernateTab(cur);
                wakeTab(cur);
                updateTabActivityStates();
            }
        }
        std::fprintf(stderr, "[display] Web render resolution set to %dx%d (%s)\n",
                     g_webW, g_webH, renderRes384 ? "384p" : "480p");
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
            std::string url = line.substr(tab + 1);
            if (!url.empty()) bookmarks.push_back({title, url});
        }
        if (bookmarks.empty()) {
            bookmarks = {
                {"DuckDuckGo Lite",   "https://lite.duckduckgo.com"},
                {"YouTube Mobile",    "https://m.youtube.com"},
                {"Wikipedia",         "https://pt.m.wikipedia.org"},
                {"Telegram Web K",    "https://web.telegram.org/k/"},
                {"BananaLinux",       "https://github.com/JorreFog/BananaLinux"},
                {"RetroAchievements", "https://retroachievements.org"}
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
            f << cleanTitle << "\t" << b.url << "\n";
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
        fs::create_directories(dataDir);
        std::ofstream f(dataDir + "/history.txt", std::ios::trunc);
        for (const auto& h : history) {
            std::string ct = h.title;
            for (char& c : ct) if (c == '\t' || c == '\n' || c == '\r') c = ' ';
            f << ct << "\t" << h.url << "\n";
        }
    }

    void saveSession() {
        if (tabs.empty()) return;
        fs::create_directories(dataDir);
        std::ofstream f(dataDir + "/session.txt", std::ios::trunc);
        f << "active=" << activeTabIdx << "\n";
        for (const WebTab* t : tabs) {
            if (!t->url.empty()) f << t->url << "\n";
        }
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
        for (const auto& u : urls) newTab(u, false);
        activeTabIdx = std::clamp(savedActive, 0, static_cast<int>(tabs.size()) - 1);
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

    void navigate(const std::string& rawUrl) {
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
        if (t->hibernated || !t->webView) wakeTab(t);
        t->url = url;
        t->loading = true;
        t->loadFinished = false;
        t->loadProgress = 0.08;
        t->framesReceived = 0;
        t->startPageFinishAtMs = 0;
        t->startPageNavStartMs = SDL_GetTicks();
        if (t->showStartPage) {
            // Keep showing Start Page with animated progress bar until the target page finishes loading (or paints)!
            t->startPageLoading = true;
        }
        scrollVelX = 0.0f;
        scrollVelY = 0.0f;
        webkit_web_view_load_uri(t->webView, url.c_str());
        syncUrlBuf();
        saveSession();
    }

    void wakeTab(WebTab* t) {
        if (!t || t->webView) return;
        t->hibernated = false;
        t->loading = true;
        t->loadFinished = false;
        t->loadProgress = 0.08;
        t->lastActiveMs = SDL_GetTicks();

        if (useEgl) {
            t->exportable = wpe_view_backend_exportable_fdo_egl_create(
                &kFdoEglClient, t, static_cast<uint32_t>(g_webW), static_cast<uint32_t>(g_webH));
        } else {
            t->exportable = wpe_view_backend_exportable_fdo_create(
                &kFdoClient, t, static_cast<uint32_t>(g_webW), static_cast<uint32_t>(g_webH));
        }
        t->wpeBackend = wpe_view_backend_exportable_fdo_get_view_backend(t->exportable);

        WebKitWebViewBackend* wkBackend = webkit_web_view_backend_new(
            t->wpeBackend,
            reinterpret_cast<GDestroyNotify>(wpe_view_backend_exportable_fdo_destroy),
            t->exportable
        );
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

    WebTab* newTab(const std::string& url = "", bool persist = true) {
        bool openStart = (url.empty() && useStartPage && hasGl);
        std::string targetUrl = openStart ? "" : (url.empty() ? SearchEngineHome(searchEngine) : url);
        auto* t = new WebTab();
        t->id = nextTabId++;
        t->url = targetUrl;
        t->title = S(lang).newTab;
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

        wakeTab(t);

        if (!tabs.empty()) pauseMediaInTab(currentTab());
        resetFullscreenOnContextSwitch();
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
        if ((totalRamMb <= 1536) || limitRam1Gb) hibernateInactiveTabs(true);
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
        if (t->pendingEglImg) {
            wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(t->exportable, t->pendingEglImg);
            t->pendingEglImg = nullptr;
        }
        if (t->currentEglImg) {
            wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(t->exportable, t->currentEglImg);
            t->currentEglImg = nullptr;
        }
        if (t->webView) g_object_unref(t->webView);
        if (t->texId) glDeleteTextures(1, &t->texId);
        delete t;

        if (idx < activeTabIdx) {
            activeTabIdx--;
        }
        if (activeTabIdx >= static_cast<int>(tabs.size())) {
            activeTabIdx = static_cast<int>(tabs.size()) - 1;
        }
        if (activeTabIdx < 0) activeTabIdx = 0;
        if (tabs[activeTabIdx]->hibernated) {
            wakeTab(tabs[activeTabIdx]);
        }
        syncUrlBuf();
        updateTabActivityStates();
        markBottomDirty(3);
        saveSession();
    }

    void dispatchSmoothScroll(double dx, double dy, int ix = -1, int iy = -1) {
        if (tabs.empty()) return;
        WebTab* t = currentTab();
        if (!t->wpeBackend) return;
        if (ix < 0) ix = g_webW / 2;
        else ix = PanelToWebX(static_cast<float>(ix));
        if (iy < 0) iy = g_webH / 2;
        else iy = PanelToWebY(static_cast<float>(iy));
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
        if (tabs.empty()) return;
        WebTab* t = currentTab();
        if (!t->wpeBackend) return;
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

    if (!t->wpeBackend) return;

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
            struct wpe_input_touch_event_raw ptDown = { wpe_input_touch_event_type_down, ms, 0, tapX, tapY };
            struct wpe_input_touch_event evDown = { &ptDown, 1, wpe_input_touch_event_type_down, 0, ms, 0 };
            struct wpe_input_touch_event_raw ptUp = { wpe_input_touch_event_type_up, ms + 16, 0, tapX, tapY };
            struct wpe_input_touch_event evUp = { &ptUp, 1, wpe_input_touch_event_type_up, 0, ms + 16, 0 };
            wpe_view_backend_dispatch_touch_event(t->wpeBackend, &evDown);
            wpe_view_backend_dispatch_touch_event(t->wpeBackend, &evUp);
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
    app.cursorInitialized = true;
    app.cursorX = std::clamp(newX, 0.0f, static_cast<float>(g_panelW - 1));
    app.cursorY = std::clamp(newY, 0.0f, static_cast<float>(g_panelH - 1));
    uint32_t now = SDL_GetTicks();
    app.cursorVisible = true;
    app.cursorLastMoveMs = now;
    app.lastActivityMs = now;

    if (app.tabs.empty()) return;
    WebTab* t = app.currentTab();
    if (!t->showStartPage && t->wpeBackend) {
        struct wpe_input_pointer_event ev{};
        ev.type = wpe_input_pointer_event_type_motion;
        ev.time = now;
        ev.x = PanelToWebX(app.cursorX);
        ev.y = PanelToWebY(app.cursorY);
        ev.button = 0;
        ev.state = 0;
        ev.modifiers = 0;
        wpe_view_backend_dispatch_pointer_event(t->wpeBackend, &ev);
    }
}

static void DispatchTopCursorClick(AppState& app, bool down, uint32_t button = 1) {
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

    if (!t->wpeBackend) return;
    if (down && !app.typeToPage) {
        app.typeToPage = true;
        app.markBottomDirty(2);
    }
    struct wpe_input_pointer_event ev{};
    ev.type = wpe_input_pointer_event_type_button;
    ev.time = now;
    ev.x = PanelToWebX(app.cursorX);
    ev.y = PanelToWebY(app.cursorY);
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
        t->url = uri;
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
    if (!t) return;
    t->loadProgress = webkit_web_view_get_estimated_load_progress(view);
    MarkUserActivity(*app);
    app->markBottomDirty(2);
}

static void OnLoadFailed(WebKitWebView* view, WebKitLoadEvent, gchar* failingUri, GError* error, gpointer userData) {
    auto* app = static_cast<AppState*>(userData);
    WebTab* t = app ? FindTabByView(app, view) : nullptr;
    if (t && t->showStartPage && t->startPageLoading) {
        t->startPageLoading = false;
        t->loading = false;
        app->showTopToast((app->lang == Lang::PtBr) ? "Falha ao carregar página" : "Failed to load page", 2200);
    }
    if (app) app->markBottomDirty(2);
    std::fprintf(stderr, "[wpe] Load failed for %s: %s\n",
                 failingUri ? failingUri : "(null)",
                 error ? error->message : "(unknown)");
}

static void OnWebProcessTerminated(WebKitWebView* view, WebKitWebProcessTerminationReason reason, gpointer userData) {
    auto* app = static_cast<AppState*>(userData);
    WebTab* t = app ? FindTabByView(app, view) : nullptr;
    uint32_t now = SDL_GetTicks();
    std::fprintf(stderr, "[wpe] WebProcess terminated! reason=%d\n", static_cast<int>(reason));
    if (t) {
        if (now - t->lastCrashMs > 20000) t->crashCount = 0;
        t->lastCrashMs = now;
        t->crashCount++;
        if (t->crashCount > 2) {
            t->loading = false;
            t->startPageLoading = false;
            t->showStartPage = false;
            app->showTopToast((app->lang == Lang::PtBr) ? "Página fechou — toque em ↻" : "Page crashed — tap ↻", 2600);
            if (app) app->markBottomDirty(2);
            std::fprintf(stderr, "[wpe] Crash-loop guard triggered (%d crashes in 20s) — stopped auto-reload.\n", t->crashCount);
            return;
        }
    }
    if (app) app->markBottomDirty(2);
    webkit_web_view_reload(view);
}

static void OnLoadChanged(WebKitWebView* view, WebKitLoadEvent event, gpointer userData) {
    auto* app = static_cast<AppState*>(userData);
    WebTab* t = FindTabByView(app, view);
    if (!t) return;
    t->loading = (event != WEBKIT_LOAD_FINISHED);
    if (event == WEBKIT_LOAD_COMMITTED || event == WEBKIT_LOAD_FINISHED) {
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
    }
    MarkUserActivity(*app);
    app->markBottomDirty(2);
    std::fprintf(stderr, "[wpe] Load event %d for %s\n", static_cast<int>(event), t->url.c_str());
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

static BananaPalette GetBananaPalette(ThemeMode theme) {
    if (theme == ThemeMode::ZenLight) {
        return {
            ImVec4(0.890f, 0.914f, 0.937f, 1.0f), // screenBg (#e3e9ef)
            ImVec4(0.973f, 0.984f, 0.992f, 1.0f), // screenBand (#f8fbfd)
            ImVec4(0.725f, 0.765f, 0.804f, 1.0f), // screenFrame (#b9c3cd)
            ImVec4(0.18f, 0.22f, 0.26f, 0.055f),  // dither
            ImVec4(0.965f, 0.980f, 0.992f, 1.0f), // panelBand
            ImVec4(0.835f, 0.867f, 0.898f, 1.0f), // panelBody (#d5dde5)
            ImVec4(0.690f, 0.733f, 0.776f, 1.0f), // panelLow  (#b0bbc6)
            ImVec4(1.000f, 1.000f, 1.000f, 1.0f), // keyBand   (#ffffff)
            ImVec4(0.882f, 0.906f, 0.929f, 1.0f), // keyBody   (#e1e7ed)
            ImVec4(0.714f, 0.753f, 0.796f, 1.0f), // keyLow    (#b6c0cb)
            ImVec4(0.153f, 0.176f, 0.200f, 1.0f), // edge      (#272d33)
            ImVec4(0.118f, 0.137f, 0.157f, 1.0f), // ink       (#1e2328)
            ImVec4(0.388f, 0.427f, 0.467f, 1.0f), // muted     (#636d77)
            ImVec4(0.133f, 0.153f, 0.173f, 1.0f), // kbdBg     (#22272c)
            ImVec4(0.961f, 0.973f, 0.984f, 1.0f), // kbdInk    (#f5f8fb)
            ImVec4(0.10f, 0.13f, 0.16f, 0.28f)    // shadow
        };
    } else if (theme == ThemeMode::PureBlack) {
        return {
            ImVec4(0.000f, 0.000f, 0.000f, 1.0f),
            ImVec4(0.100f, 0.100f, 0.120f, 1.0f),
            ImVec4(0.040f, 0.040f, 0.050f, 1.0f),
            ImVec4(1.00f, 1.00f, 1.00f, 0.04f),
            ImVec4(0.190f, 0.190f, 0.220f, 1.0f),
            ImVec4(0.085f, 0.085f, 0.102f, 1.0f),
            ImVec4(0.025f, 0.025f, 0.035f, 1.0f),
            ImVec4(0.220f, 0.220f, 0.255f, 1.0f),
            ImVec4(0.110f, 0.110f, 0.130f, 1.0f),
            ImVec4(0.035f, 0.035f, 0.045f, 1.0f),
            ImVec4(0.760f, 0.750f, 0.720f, 1.0f),
            ImVec4(0.945f, 0.940f, 0.920f, 1.0f),
            ImVec4(0.580f, 0.570f, 0.540f, 1.0f),
            ImVec4(0.920f, 0.910f, 0.880f, 1.0f),
            ImVec4(0.070f, 0.070f, 0.085f, 1.0f),
            ImVec4(0.00f, 0.00f, 0.00f, 0.55f)
        };
    }
    // BananaOS Dark (RndsUI.cpp darkPal)
    return {
        ImVec4(0.090f, 0.086f, 0.110f, 1.0f), // screenBg (#17161c)
        ImVec4(0.180f, 0.169f, 0.200f, 1.0f), // screenBand (#2e2b33)
        ImVec4(0.043f, 0.039f, 0.051f, 1.0f), // screenFrame (#0b0a0d)
        ImVec4(1.00f, 1.00f, 1.00f, 0.055f),  // dither
        ImVec4(0.235f, 0.216f, 0.263f, 1.0f), // panelBand (#3c3743)
        ImVec4(0.133f, 0.125f, 0.161f, 1.0f), // panelBody (#222029)
        ImVec4(0.055f, 0.051f, 0.071f, 1.0f), // panelLow  (#0e0d12)
        ImVec4(0.275f, 0.255f, 0.310f, 1.0f), // keyBand
        ImVec4(0.165f, 0.157f, 0.196f, 1.0f), // keyBody
        ImVec4(0.067f, 0.063f, 0.086f, 1.0f), // keyLow
        ImVec4(0.863f, 0.839f, 0.784f, 1.0f), // edge (#dcd6c8)
        ImVec4(0.945f, 0.929f, 0.886f, 1.0f), // ink  (#f1ede2)
        ImVec4(0.639f, 0.616f, 0.557f, 1.0f), // muted (#a39d8e)
        ImVec4(0.945f, 0.929f, 0.886f, 1.0f), // kbdBg
        ImVec4(0.090f, 0.086f, 0.110f, 1.0f), // kbdInk
        ImVec4(0.00f, 0.00f, 0.00f, 0.42f)    // shadow
    };
}

// Draws authentic BananaOS 3-layer tactile beveled box (top highlight band + body + bottom bevel lip + crisp pixel outline)
static void DrawBananaBox(ImDrawList* dl, ImVec2 pMin, ImVec2 pMax, float rounding,
                          const ImVec4& bandCol, const ImVec4& bodyCol, const ImVec4& lowCol,
                          const ImVec4& edgeCol, const ImVec4& shadowCol, float borderThick = 2.0f) {
    float w = pMax.x - pMin.x;
    float h = pMax.y - pMin.y;
    if (w <= 2.0f || h <= 2.0f) return;
    float r = std::min(rounding, std::min(w, h) * 0.45f);

    if (shadowCol.w > 0.01f) {
        dl->AddRectFilled(
            ImVec2(pMin.x + Sx(1.5f), pMin.y + Sx(3.0f)),
            ImVec2(pMax.x + Sx(2.0f), pMax.y + Sx(3.5f)),
            ImGui::ColorConvertFloat4ToU32(shadowCol), r
        );
    }

    dl->AddRectFilled(pMin, pMax, ImGui::ColorConvertFloat4ToU32(bodyCol), r);

    float lipH = std::clamp(h * 0.13f, Sx(3.0f), Sx(5.5f));
    float inset = std::max(1.0f, borderThick * 0.75f);
    if (h > lipH * 2.4f && w > inset * 2.0f) {
        dl->PushClipRect(ImVec2(pMin.x + inset, pMin.y + inset),
                         ImVec2(pMax.x - inset, pMax.y - inset), true);
        dl->AddRectFilled(
            ImVec2(pMin.x + inset, pMin.y + inset),
            ImVec2(pMax.x - inset, pMin.y + inset + lipH),
            ImGui::ColorConvertFloat4ToU32(bandCol), std::max(1.0f, r - 1.5f)
        );
        dl->AddRectFilled(
            ImVec2(pMin.x + inset, pMax.y - inset - lipH),
            ImVec2(pMax.x - inset, pMax.y - inset),
            ImGui::ColorConvertFloat4ToU32(lowCol), std::max(1.0f, r - 1.5f)
        );
        dl->PopClipRect();
    }

    dl->AddRect(pMin, pMax, ImGui::ColorConvertFloat4ToU32(edgeCol), r, 0, Sx(borderThick));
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
    const BananaPalette pal = GetBananaPalette(theme);

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f;
    style.ChildRounding = Sx(9.0f);
    style.FrameRounding = Sx(8.0f);
    style.GrabRounding = Sx(7.0f);
    style.ScrollbarRounding = Sx(7.0f);
    style.ScrollbarSize = Sx(7.0f);
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 0.0f;
    style.FrameBorderSize = 1.5f;
    style.WindowPadding = ImVec2(Sx(10.0f), Sx(8.0f));
    style.ItemSpacing = ImVec2(Sx(6.0f), Sx(6.0f));
    style.FramePadding = ImVec2(Sx(9.0f), Sx(6.0f));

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

bool DrawZenToggle(const char* id, bool* v, const ImVec4& accent, bool isDark) {
    float h = Sx(24.0f);
    float w = Sx(44.0f);
    float radius = h * 0.5f;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
    if (clicked) *v = !(*v);

    ImU32 bgCol = *v
        ? ImGui::ColorConvertFloat4ToU32(accent)
        : (isDark ? IM_COL32(62, 62, 70, 255) : IM_COL32(180, 190, 202, 255));
    ImU32 borderCol = isDark ? IM_COL32(220, 214, 200, 220) : IM_COL32(39, 45, 51, 220);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), bgCol, radius);
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), borderCol, radius, 0, 1.5f);

    float pad = Sx(3.0f);
    float thumbR = radius - pad;
    float cx = *v ? (p.x + w - radius) : (p.x + radius);
    dl->AddCircleFilled(ImVec2(cx, p.y + radius), thumbR, IM_COL32(255, 255, 255, 255), 18);
    return clicked;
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
static void DrawStarIcon(ImDrawList* dl, ImVec2 c, float outerR, ImU32 col, bool filled) {
    constexpr float kPi = 3.14159265f;
    float innerR = outerR * 0.44f;
    ImVec2 pts[10];
    for (int i = 0; i < 10; ++i) {
        float ang = -kPi * 0.5f + i * (kPi / 5.0f);
        float rad = (i % 2 == 0) ? outerR : innerR;
        pts[i] = ImVec2(c.x + std::cos(ang) * rad, c.y + std::sin(ang) * rad);
    }
    if (filled) {
        for (int i = 0; i < 10; ++i) {
            dl->AddTriangleFilled(c, pts[i], pts[(i + 1) % 10], col);
        }
    } else {
        dl->AddPolyline(pts, 10, col, ImDrawFlags_Closed, Sx(1.65f));
    }
}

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

static void DrawMoonIcon(ImDrawList* dl, ImVec2 c, float r, ImU32 col) {
    // True crescent quad-strip polygon (works cleanly over any transparent/gradient background!)
    constexpr float kPi = 3.14159265f;
    const int segs = 14;
    float aStart = -kPi * 0.36f;
    float aEnd   =  kPi * 1.18f;
    ImVec2 outer[segs + 1];
    ImVec2 inner[segs + 1];
    for (int i = 0; i <= segs; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(segs);
        float ang = aStart + (aEnd - aStart) * t;
        outer[i] = ImVec2(c.x + std::cos(ang) * r, c.y + std::sin(ang) * r);
        float thickness = std::sin(t * kPi); // tapers smoothly to sharp crescent tips!
        float ri = r * (1.0f - 0.48f * thickness);
        inner[i] = ImVec2(c.x + std::cos(ang) * ri + r * 0.14f * thickness,
                          c.y + std::sin(ang) * ri - r * 0.08f * thickness);
    }
    for (int i = 0; i < segs; ++i) {
        dl->AddQuadFilled(outer[i], outer[i + 1], inner[i + 1], inner[i], col);
    }
}

static void DrawFullscreenIcon(ImDrawList* dl, ImVec2 c, float h, ImU32 col, bool isExit) {
    float arm = h * 0.58f;
    float th = Sx(1.75f);
    if (!isExit) {
        // 4 outward-pointing corner brackets
        dl->AddLine(ImVec2(c.x - h, c.y - h), ImVec2(c.x - h + arm, c.y - h), col, th);
        dl->AddLine(ImVec2(c.x - h, c.y - h), ImVec2(c.x - h, c.y - h + arm), col, th);

        dl->AddLine(ImVec2(c.x + h, c.y - h), ImVec2(c.x + h - arm, c.y - h), col, th);
        dl->AddLine(ImVec2(c.x + h, c.y - h), ImVec2(c.x + h, c.y - h + arm), col, th);

        dl->AddLine(ImVec2(c.x - h, c.y + h), ImVec2(c.x - h + arm, c.y + h), col, th);
        dl->AddLine(ImVec2(c.x - h, c.y + h), ImVec2(c.x - h, c.y + h - arm), col, th);

        dl->AddLine(ImVec2(c.x + h, c.y + h), ImVec2(c.x + h - arm, c.y + h), col, th);
        dl->AddLine(ImVec2(c.x + h, c.y + h), ImVec2(c.x + h, c.y + h - arm), col, th);
    } else {
        // 4 inward-pointing collapse corner brackets
        float in = h * 0.34f;
        dl->AddLine(ImVec2(c.x - h, c.y - in), ImVec2(c.x - in, c.y - in), col, th);
        dl->AddLine(ImVec2(c.x - in, c.y - h), ImVec2(c.x - in, c.y - in), col, th);

        dl->AddLine(ImVec2(c.x + h, c.y - in), ImVec2(c.x + in, c.y - in), col, th);
        dl->AddLine(ImVec2(c.x + in, c.y - h), ImVec2(c.x + in, c.y - in), col, th);

        dl->AddLine(ImVec2(c.x - h, c.y + in), ImVec2(c.x - in, c.y + in), col, th);
        dl->AddLine(ImVec2(c.x - in, c.y + h), ImVec2(c.x - in, c.y + in), col, th);

        dl->AddLine(ImVec2(c.x + h, c.y + in), ImVec2(c.x + in, c.y + in), col, th);
        dl->AddLine(ImVec2(c.x + in, c.y + h), ImVec2(c.x + in, c.y + in), col, th);
    }
}

bool DrawGlassButton(AppState& app, const char* label, ImVec2 size, BtnStyle bstyle = BtnStyle::Secondary, bool allowRepeat = false) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const auto& acc = kAccents[app.accentIdx];
    const BananaPalette pal = GetBananaPalette(app.theme);

    if (allowRepeat) ImGui::PushButtonRepeat(true);
    bool clicked = ImGui::InvisibleButton(label, size);
    bool held = ImGui::IsItemActive();
    bool hovered = ImGui::IsItemHovered();
    if (allowRepeat) ImGui::PopButtonRepeat();

    ImVec2 pMax(p.x + size.x, p.y + size.y);
    float rounding = Sx(8.0f);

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
    const BananaPalette pal = GetBananaPalette(app.theme);
    const auto& acc = kAccents[app.accentIdx];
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

    DrawBananaBox(dl, p, ImVec2(p.x + totalW, p.y + h), Sx(7.5f), band, body, low, pal.edge, pal.shadow, 1.9f);

    ImVec2 bMin(p.x + Sx(8.0f), p.y + (h - badgeH) * 0.5f);
    ImVec2 bMax(bMin.x + badgeW, bMin.y + badgeH);
    dl->AddRectFilled(bMin, bMax, ImGui::ColorConvertFloat4ToU32(pal.kbdBg), Sx(4.0f));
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
        const auto& acc = kAccents[app.accentIdx];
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

    // 1. Background fill matching active theme (Zen Dark / Pure Black / Zen Light)
    ImU32 bgCol = (app.theme == ThemeMode::PureBlack)
                      ? IM_COL32(0, 0, 0, 255)
                      : (dark ? IM_COL32(18, 18, 21, 255) : IM_COL32(246, 246, 250, 255));
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, H), bgCol);

    // Subtle dot-grid pattern (matching user's mockup!)
    ImU32 dotCol = (app.theme == ThemeMode::PureBlack)
                       ? IM_COL32(255, 255, 255, 20)
                       : (dark ? IM_COL32(255, 255, 255, 22) : IM_COL32(0, 0, 0, 22));
    float dotStep = Sx(14.0f);
    float dotR = std::max(0.8f, Sx(0.95f));
    for (float y = dotStep * 0.5f; y < H; y += dotStep) {
        for (float x = dotStep * 0.5f; x < W; x += dotStep) {
            dl->AddCircleFilled(ImVec2(x, y), dotR, dotCol, 4);
        }
    }

    const float marginX = Sx(44.0f);
    const float contentW = W - marginX * 2.0f;

    // 2. Top-Right Time-of-Day Greeting + Accent Name + Circular Avatar
    const float avatarR = Sx(18.0f);
    const ImVec2 avatarCenter(W - marginX - avatarR, Sx(42.0f));
    DrawAvatarCircle(app, dl, avatarCenter, avatarR);

    std::string greet = GetTimeGreeting(app.lang);
    std::string greetPrefix = app.userName.empty() ? greet : (greet + ", ");
    ImFont* fBold = app.fontBold ? app.fontBold : ImGui::GetFont();
    ImFont* fReg  = app.fontRegular ? app.fontRegular : ImGui::GetFont();
    float greetSize = Sx(16.0f);

    ImVec2 prefSz = fBold->CalcTextSizeA(greetSize, FLT_MAX, 0.0f, greetPrefix.c_str());
    ImVec2 nameSz = app.userName.empty()
                        ? ImVec2(0, 0)
                        : fBold->CalcTextSizeA(greetSize, FLT_MAX, 0.0f, app.userName.c_str());
    float greetRight = avatarCenter.x - avatarR - Sx(12.0f);
    float greetX = greetRight - (prefSz.x + nameSz.x);
    float greetY = avatarCenter.y - prefSz.y * 0.5f;

    ImU32 mainTxtCol = dark ? IM_COL32(242, 242, 248, 255) : IM_COL32(22, 22, 28, 255);
    ImU32 mutedTxtCol = dark ? IM_COL32(160, 162, 174, 255) : IM_COL32(95, 97, 108, 255);
    dl->AddText(fBold, greetSize, ImVec2(greetX, greetY), mainTxtCol, greetPrefix.c_str());
    if (!app.userName.empty()) {
        dl->AddText(fBold, greetSize, ImVec2(greetX + prefSz.x, greetY),
                    ImGui::ColorConvertFloat4ToU32(acc.color), app.userName.c_str());
    }

    // 3. Large Search Bar + Accent IR/GO Button (Liquid Glass / Flat aware)
    const float barY = Sx(86.0f);
    const float barH = Sx(48.0f);
    const float barR = Sx(12.0f);
    const float goW  = Sx(62.0f);
    const float goGap = Sx(10.0f);
    const float searchW = contentW - goW - goGap;

    ImVec2 sMin(marginX, barY);
    ImVec2 sMax(marginX + searchW, barY + barH);
    app.startSearchRect = {sMin.x, sMin.y, sMax.x, sMax.y};

    // Soft drop shadow (especially nice in Light mode, matching mockup)
    if (!dark) {
        dl->AddRectFilled(ImVec2(sMin.x, sMin.y + Sx(3.0f)), ImVec2(sMax.x, sMax.y + Sx(4.0f)),
                          IM_COL32(0, 0, 0, 24), barR);
    }

    ImVec4 searchBase = (app.theme == ThemeMode::PureBlack)
                            ? ImVec4(0.11f, 0.11f, 0.13f, 1.0f)
                            : (dark ? ImVec4(0.17f, 0.17f, 0.19f, 1.0f) : ImVec4(0.96f, 0.96f, 0.98f, 1.0f));
    DrawLiquidGlassRect(dl, sMin, sMax, barR, searchBase, dark, false, app.glassButtons);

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
        // Subtle traveling shimmer highlight inside the progress bar so user feels live momentum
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
    float querySize = Sx(16.5f);
    ImVec2 qSz = fBold->CalcTextSizeA(querySize, FLT_MAX, 0.0f, displayQuery.c_str());
    float qx = sMin.x + Sx(18.0f);
    float qy = sMin.y + (barH - qSz.y) * 0.5f;
    ImU32 qCol = hasQuery ? mainTxtCol : (dark ? IM_COL32(228, 228, 236, 235) : IM_COL32(26, 26, 32, 235));
    dl->PushClipRect(ImVec2(sMin.x + Sx(10.0f), sMin.y), ImVec2(sMax.x - Sx(12.0f), sMax.y), true);
    dl->AddText(fBold, querySize, ImVec2(qx, qy), qCol, displayQuery.c_str());
    // Blinking cursor when typing in URL/Search bar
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

    if (!dark) {
        dl->AddRectFilled(ImVec2(gMin.x, gMin.y + Sx(3.0f)), ImVec2(gMax.x, gMax.y + Sx(4.0f)),
                          IM_COL32(0, 0, 0, 28), barR);
    }
    DrawLiquidGlassRect(dl, gMin, gMax, barR, acc.color, dark, true, app.glassButtons);
    ImVec2 goSz = fBold->CalcTextSizeA(Sx(16.0f), FLT_MAX, 0.0f, str.goBtn);
    dl->AddText(fBold, Sx(16.0f),
                ImVec2(gMin.x + (goW - goSz.x) * 0.5f, gMin.y + (barH - goSz.y) * 0.5f),
                ImGui::ColorConvertFloat4ToU32(acc.textOnAccent), str.goBtn);

    // 4. Subtle Horizontal Divider Line
    const float divY = Sx(158.0f);
    ImU32 divCol = dark ? IM_COL32(255, 255, 255, 42) : IM_COL32(0, 0, 0, 32);
    dl->AddLine(ImVec2(marginX, divY), ImVec2(W - marginX, divY), divCol, 1.0f);

    // 5. Colorful Bookmark Cards Grid (4 columns x up to 3 rows = 12 cards)
    app.startCardRects.clear();
    if (app.bookmarks.empty()) {
        ImVec2 emptySz = fReg->CalcTextSizeA(Sx(15.0f), FLT_MAX, 0.0f, str.noBookmarks);
        dl->AddText(fReg, Sx(15.0f),
                    ImVec2((W - emptySz.x) * 0.5f, Sx(225.0f)),
                    mutedTxtCol, str.noBookmarks);
        return;
    }

    const int cols = 4;
    const size_t maxCards = std::min<size_t>(app.bookmarks.size(), 12);
    const float gapX = Sx(14.0f);
    const float gapY = Sx(15.0f);
    const float cardW = (contentW - gapX * (cols - 1)) / static_cast<float>(cols);
    const float cardH = Sx(68.0f);
    const float cardR = Sx(12.0f);
    const float gridTop = Sx(180.0f);

    for (size_t i = 0; i < maxCards; ++i) {
        const auto& bm = app.bookmarks[i];
        app.requestFavicon(bm.url); // lazy-cache favicon once per domain

        int row = static_cast<int>(i) / cols;
        int col = static_cast<int>(i) % cols;
        ImVec2 cMin(marginX + col * (cardW + gapX), gridTop + row * (cardH + gapY));
        ImVec2 cMax(cMin.x + cardW, cMin.y + cardH);
        app.startCardRects.push_back({{cMin.x, cMin.y, cMax.x, cMax.y}, bm.url});

        ImVec4 base = GetBookmarkCardColor(app, bm.url);

        // Soft elevation shadow
        dl->AddRectFilled(
            ImVec2(cMin.x, cMin.y + Sx(3.0f)), ImVec2(cMax.x, cMax.y + Sx(4.0f)),
            dark ? IM_COL32(0, 0, 0, 72) : IM_COL32(0, 0, 0, 34), cardR
        );

        DrawLiquidGlassRect(dl, cMin, cMax, cardR, base, dark, true, app.glassButtons);

        // Centered frosted favicon badge + crisp site title underneath
        float badgeSz = Sx(28.0f);
        float iconSz  = Sx(20.0f);
        ImVec2 badgeMin(cMin.x + (cardW - badgeSz) * 0.5f, cMin.y + Sx(8.0f));
        ImVec2 badgeMax(badgeMin.x + badgeSz, badgeMin.y + badgeSz);
        dl->AddRectFilled(badgeMin, badgeMax, IM_COL32(255, 255, 255, 48), Sx(8.0f));
        DrawFaviconAt(app, dl, bm.url,
                      ImVec2(badgeMin.x + (badgeSz - iconSz) * 0.5f, badgeMin.y + (badgeSz - iconSz) * 0.5f),
                      iconSz);

        std::string title = TruncateUtf8(bm.title.empty() ? ExtractDomain(bm.url) : bm.title, 13);
        float lblSize = Sx(13.0f);
        ImVec2 ts = fBold->CalcTextSizeA(lblSize, FLT_MAX, 0.0f, title.c_str());
        float tx = cMin.x + (cardW - ts.x) * 0.5f;
        float ty = badgeMax.y + Sx(6.0f);

        float lum = 0.299f * base.x + 0.587f * base.y + 0.114f * base.z;
        ImU32 cardTxt = (lum > 0.70f) ? IM_COL32(18, 18, 22, 255) : IM_COL32(255, 255, 255, 255);
        if (lum <= 0.70f) {
            dl->AddText(fBold, lblSize, ImVec2(tx, ty + 1.0f), IM_COL32(0, 0, 0, 95), title.c_str());
        }
        dl->AddText(fBold, lblSize, ImVec2(tx, ty), cardTxt, title.c_str());
    }
}

// -------------------- DRAWING --------------------
void DrawTopScreen(AppState& app) {
    WebTab* tab = app.currentTab();
    if (tab->eglImgDirty && tab->pendingEglImg && tab->texId && g_glEGLImageTargetTexture2DOES) {
        struct wpe_fdo_egl_exported_image* prev = tab->currentEglImg;
        tab->currentEglImg = tab->pendingEglImg;
        tab->pendingEglImg = nullptr;
        tab->eglImgDirty = false;

        glBindTexture(GL_TEXTURE_2D, tab->texId);
        g_glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, wpe_fdo_egl_exported_image_get_egl_image(tab->currentEglImg));
        glBindTexture(GL_TEXTURE_2D, 0);

        if (prev) {
            wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(tab->exportable, prev);
        }
    } else if (tab->texDirty && tab->texId) {
        GLenum fmt = g_hasBgraExt ? GL_BGRA_EXT : GL_RGBA;
        glBindTexture(GL_TEXTURE_2D, tab->texId);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, g_webW, g_webH, fmt, GL_UNSIGNED_BYTE, tab->rgbaBuf.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        tab->texDirty = false;
    }

    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    if (tab->showStartPage) {
        DrawStartPage(app);
    } else {
        bg->AddImage(static_cast<ImTextureID>(tab->texId),
                     ImVec2(0.0f, 0.0f), ImVec2(static_cast<float>(g_panelW), static_cast<float>(g_panelH)));
    }

    // Virtual cursor on top screen (controlled by Left Stick + L3 or bottom Trackpad)
    if (app.cursorVisible || app.trackpadMode) {
        uint32_t curNow = SDL_GetTicks();
        if (!app.trackpadMode && app.cursorLastMoveMs > 0 && (curNow - app.cursorLastMoveMs > 12000)) {
            app.cursorVisible = false;
        } else {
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
        const auto& acc = kAccents[app.accentIdx];
        const BananaPalette pal = GetBananaPalette(app.theme);
        const float pillW = Sx(226.0f);
        const float pillH = Sx(38.0f);
        const float px = (static_cast<float>(g_panelW) - pillW) * 0.5f;
        const float py = (!app.topToastText.empty() && SDL_GetTicks() < app.topToastUntil) ? Sx(56.0f) : Sx(14.0f);

        DrawBananaBox(bg, ImVec2(px, py), ImVec2(px + pillW, py + pillH), Sx(10.0f),
                      pal.panelBand, pal.panelBody, pal.panelLow, pal.edge, pal.shadow, 2.0f);

        ImFont* fB = app.fontBold ? app.fontBold : ImGui::GetFont();
        float fSz = Sx(16.0f);
        const char* volLbl = (app.lang == Lang::PtBr) ? "Vol" : "Vol";
        ImVec2 lSz = fB->CalcTextSizeA(fSz, FLT_MAX, 0.0f, volLbl);
        bg->AddText(fB, fSz, ImVec2(px + Sx(12.0f), py + (pillH - lSz.y) * 0.5f - Sx(0.5f)),
                    ImGui::ColorConvertFloat4ToU32(pal.ink), volLbl);

        char pctTxt[16];
        if (app.volHudMuted || app.volHudPct == 0) {
            std::snprintf(pctTxt, sizeof(pctTxt), (app.lang == Lang::PtBr) ? "Mudo" : "Mute");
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
        const auto& acc = kAccents[app.accentIdx];
        bg->AddRectFilled(ImVec2(px, py), ImVec2(px + pillW, py + pillH), IM_COL32(16, 16, 20, 225), Sx(12.0f));
        bg->AddRect(ImVec2(px, py), ImVec2(px + pillW, py + pillH),
                    ImGui::ColorConvertFloat4ToU32(ImVec4(acc.color.x, acc.color.y, acc.color.z, 0.85f)),
                    Sx(12.0f), 0, 1.5f);
        bg->AddText(ImVec2(px + padX, py + padY), IM_COL32(245, 245, 250, 255), app.topToastText.c_str());
    }
}

// Helper: executes a BananaOS keyboard key action (shared by touch keycaps and physical X/Y/START shortcuts)
static void TriggerBananaKey(AppState& app, const char* key, const std::string& label) {
    if (std::strcmp(key, "SHFT") == 0) {
        app.shiftOn = !app.shiftOn;
    } else if (std::strcmp(key, "#+=") == 0) {
        app.kbLayer = KbLayer::Sym;
    } else if (std::strcmp(key, "áç") == 0) {
        app.kbLayer = KbLayer::Accents;
    } else if (std::strcmp(key, "abc") == 0) {
        app.kbLayer = KbLayer::Alpha;
    } else if (app.editingProfileName) {
        if (std::strcmp(key, "DEL") == 0) {
            PopLastUtf8Char(app.userName);
        } else if (std::strcmp(key, "SPACE") == 0) {
            if (app.userName.size() < 24) app.userName += ' ';
        } else if (std::strcmp(key, "DONE") == 0) {
            app.saveSettings();
            app.editingProfileName = false;
            app.mode = DeckMode::Settings;
            app.settingsInCategory = true;
            app.settingsCatIdx = 2; // General
        } else if (app.userName.size() + label.size() <= 24) {
            app.userName += label;
            if (app.shiftOn && label.size() == 1) app.shiftOn = false;
        }
    } else if (app.typeToPage) {
        if (std::strcmp(key, "DEL") == 0) app.dispatchKeySym(0xff08, 0);
        else if (std::strcmp(key, "SPACE") == 0) app.dispatchKeySym(0x0020, ' ');
        else if (std::strcmp(key, "DONE") == 0) app.dispatchKeySym(0xff0d, '\r');
        else {
            app.sendUtf8ToPage(label);
            if (app.shiftOn && label.size() == 1) app.shiftOn = false;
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
            if (app.shiftOn && label.size() == 1) app.shiftOn = false;
        }
    }
    app.markBottomDirty(3);
}

void DrawKeyboard(AppState& app) {
    const auto& str = S(app.lang);
    const auto& acc = kAccents[app.accentIdx];
    const BananaPalette pal = GetBananaPalette(app.theme);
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
                                   ? ((app.lang == Lang::PtBr) ? "Digite um nome..." : "Type a name...")
                                   : app.userName;
        bool isPlaceholder = app.userName.empty();
        ImFont* fR = app.fontRegular ? app.fontRegular : ImGui::GetFont();
        float fSz = Sx(16.5f);
        ImVec2 ts = fR->CalcTextSizeA(fSz, FLT_MAX, 0.0f, dispText.c_str());
        dl->AddText(fR, fSz, ImVec2(curX, bMin.y + (boxH - ts.y) * 0.5f - Sx(0.5f)),
                    ImGui::ColorConvertFloat4ToU32(isPlaceholder ? pal.muted : pal.ink), dispText.c_str());

        ImGui::Dummy(ImVec2(availW, boxH));
    }

    // 2. Compact 4-Row x 10-Column Keycap Grid (no top number row, no .com/https shortcuts)
    static const char* kAlpha4[4][10] = {
        {"q","w","e","r","t","y","u","i","o","p"},
        {"a","s","d","f","g","h","j","k","l",";"},
        {"z","x","c","v","b","n","m",",",".","/"},
        {"SHFT","#+=","SPACE","DEL","DONE", nullptr, nullptr, nullptr, nullptr, nullptr}
    };
    static const char* kSym4[4][10] = {
        {"1","2","3","4","5","6","7","8","9","0"},
        {"@","#","$","%","&","*","-","_","=","+"},
        {"(",")","[","]","{","}","!","?",":","/"},
        {"SHFT","áç","SPACE","DEL","DONE", nullptr, nullptr, nullptr, nullptr, nullptr}
    };
    static const char* kAcc4[4][10] = {
        {"á","à","â","ã","é","ê","í","ó","ô","õ"},
        {"ú","ç","ñ","ü","Á","À","Â","Ã","É","Ê"},
        {"Í","Ó","Ô","Õ","Ú","Ç","~","'","\"","\\"},
        {"SHFT","abc","SPACE","DEL","DONE", nullptr, nullptr, nullptr, nullptr, nullptr}
    };

    const float footerH = Sx(32.0f);
    const float gridAvailH = std::max(Sx(150.0f), ImGui::GetContentRegionAvail().y - footerH - Sx(10.0f));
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
            if (app.kbLayer == KbLayer::Alpha) key = kAlpha4[r][c];
            else if (app.kbLayer == KbLayer::Sym) key = kSym4[r][c];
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
                label = app.editingProfileName
                            ? str.saveNameBtn
                            : (app.typeToPage ? str.sendBtn : ((app.lang == Lang::PtBr) ? "Ir" : "Done"));
                allowRepeat = false;
                if (!app.typeToPage || app.editingProfileName) isAccent = true;
            } else if (std::strcmp(key, "#+=") == 0) {
                label = "123";
                allowRepeat = false;
            } else if (std::strcmp(key, "abc") == 0) {
                isAccent = true;
                allowRepeat = false;
            } else if (std::strcmp(key, "áç") == 0) {
                isAccent = true;
                allowRepeat = false;
            } else if (app.kbLayer == KbLayer::Alpha && app.shiftOn && label.size() == 1 &&
                       label[0] >= 'a' && label[0] <= 'z') {
                label[0] = static_cast<char>(label[0] - 'a' + 'A');
            }

            bool useSmallFont = (label.size() > 2);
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

    // 3. Bottom BananaOS Controller Hint Strip (always fits cleanly above bottom edge)
    const float gridBottomY = ImGui::GetCursorPosY();
    const float targetFooterY = std::max(gridBottomY + Sx(4.0f),
                                         ImGui::GetWindowHeight() - footerH - ImGui::GetStyle().WindowPadding.y);
    ImGui::SetCursorPosY(targetFooterY);
    const float rowMaxX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    if (app.editingProfileName) {
        if (DrawBananaHintChip(app, "##bh_cancel", "B", (app.lang == Lang::PtBr) ? "Voltar" : "Back", footerH)) {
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
        if (DrawBananaHintChip(app, "##bh_page", "B",
                               (app.lang == Lang::PtBr) ? "Página" : "Page",
                               footerH)) {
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
        if (DrawBananaHintChip(app, "##bh_cfg", "START",
                               (app.lang == Lang::PtBr) ? "Config." : "Settings",
                               footerH)) {
            app.mode = DeckMode::Settings;
            app.settingsInCategory = false;
        }
    } else {
        if (DrawBananaHintChip(app, "##bh_back", "B",
                               (app.lang == Lang::PtBr) ? "Voltar" : "Back",
                               footerH)) {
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
        if (DrawBananaHintChip(app, "##bh_cfg2", "START",
                               (app.lang == Lang::PtBr) ? "Config." : "Settings",
                               footerH)) {
            app.mode = DeckMode::Settings;
            app.settingsInCategory = false;
        }
    }
}

void DrawTrackpad(AppState& app) {
    const auto& str = S(app.lang);
    const BananaPalette pal = GetBananaPalette(app.theme);
    WebTab* tab = app.currentTab();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool pt = (app.lang == Lang::PtBr);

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

    const char* tpHint = pt ? "Trackpad  •  Arraste para mover  •  Toque para clicar"
                            : "Trackpad  •  Drag to move  •  Tap to click";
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
            DispatchTopCursorClick(app, true, 1);
            DispatchTopCursorClick(app, false, 1);
        }
        app.tpActive = false;
        app.tpDragged = false;
    }

    // 2. Right Navigation Buttons Column (pixel-exact alignment with padMin.y .. padMax.y)
    const float sideX = padMax.x + gap;
    const float btnGap = Sx(6.0f);
    const float btnH = std::floor((areaH - btnGap * 3.0f) / 4.0f);
    const float y0 = padMin.y;
    const float y1 = y0 + btnH + btnGap;
    const float y2 = y1 + btnH + btnGap;
    const float y3 = y2 + btnH + btnGap;
    const float h3 = std::max(btnH, padMax.y - y3);

    ImGui::SetCursorScreenPos(ImVec2(sideX, y0));
    if (DrawGlassButton(app, "▲##tp_up", ImVec2(sideW, btnH), BtnStyle::Secondary, true)) {
        app.dispatchSmoothScroll(0.0, 120.0, static_cast<int>(app.cursorX), static_cast<int>(app.cursorY));
    }

    ImGui::SetCursorScreenPos(ImVec2(sideX, y1));
    if (DrawGlassButton(app, "▼##tp_dn", ImVec2(sideW, btnH), BtnStyle::Secondary, true)) {
        app.dispatchSmoothScroll(0.0, -120.0, static_cast<int>(app.cursorX), static_cast<int>(app.cursorY));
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
    if (DrawGlassButton(app, pt ? "Clique##tp_clk" : "Click##tp_clk", ImVec2(sideW, h3), BtnStyle::Primary)) {
        DispatchTopCursorClick(app, true, 1);
        DispatchTopCursorClick(app, false, 1);
    }

    // 3. Bottom BananaOS Controller Hint Strip (exact same Y position as Keyboard mode!)
    ImGui::SetCursorPos(ImVec2(ImGui::GetStyle().WindowPadding.x, targetFooterY));
    const float rowMaxX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    if (DrawBananaHintChip(app, "##tp_back", "B", pt ? "Voltar" : "Back", footerH)) {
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
    if (DrawBananaHintChip(app, "##tp_cfg", "START", pt ? "Config." : "Settings", footerH)) {
        app.mode = DeckMode::Settings;
        app.settingsInCategory = false;
    }
}

// Draws the BananaOS beveled header box ("Display & sound          01 / 11")
static void DrawBananaMenuHeader(AppState& app, const char* title, int oneBasedIdx, int totalCount) {
    const BananaPalette pal = GetBananaPalette(app.theme);
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = Sx(46.0f);
    ImVec2 pMin = ImGui::GetCursorScreenPos();
    ImVec2 pMax(pMin.x + w, pMin.y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    DrawBananaBox(dl, pMin, pMax, Sx(10.0f), pal.panelBand, pal.panelBody, pal.panelLow, pal.edge, pal.shadow, 2.0f);

    ImFont* fB = app.fontBold ? app.fontBold : ImGui::GetFont();
    ImFont* fR = app.fontRegular ? app.fontRegular : ImGui::GetFont();
    ImVec2 tSz = fB->CalcTextSizeA(Sx(22.0f), FLT_MAX, 0.0f, title);
    dl->AddText(fB, Sx(22.0f), ImVec2(pMin.x + Sx(16.0f), pMin.y + (h - tSz.y) * 0.5f - Sx(0.5f)),
                ImGui::ColorConvertFloat4ToU32(pal.ink), title);

    if (totalCount > 0) {
        char cbuf[24];
        std::snprintf(cbuf, sizeof(cbuf), "%02d / %02d", std::clamp(oneBasedIdx, 1, totalCount), totalCount);
        ImVec2 cSz = fR->CalcTextSizeA(Sx(18.0f), FLT_MAX, 0.0f, cbuf);
        dl->AddText(fR, Sx(18.0f), ImVec2(pMax.x - cSz.x - Sx(16.0f), pMin.y + (h - cSz.y) * 0.5f),
                    ImGui::ColorConvertFloat4ToU32(pal.muted), cbuf);
    }
    ImGui::Dummy(ImVec2(w, h));
}

// Draws one full-width BananaOS beveled option row ("Volume            ◀ 50% ▶")
static int DrawBananaOptionRow(AppState& app, int idx, int& selectedIdx, const char* id,
                               const char* leftLabel, const char* rightValue, bool showArrows, bool scrollToSelected) {
    const BananaPalette pal = GetBananaPalette(app.theme);
    const auto& acc = kAccents[app.accentIdx];
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = Sx(52.0f);
    ImVec2 pMin = ImGui::GetCursorScreenPos();
    ImVec2 pMax(pMin.x + w, pMin.y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
    bool held = ImGui::IsItemActive();
    int action = 0;

    if (clicked) {
        selectedIdx = idx;
        float mx = ImGui::GetIO().MousePos.x;
        if (showArrows && mx >= pMax.x - Sx(170.0f) && mx < pMax.x - Sx(90.0f)) {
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

    DrawBananaBox(dl, pMin, pMax, Sx(10.0f), band, body, low, pal.edge, pal.shadow, sel ? 2.3f : 2.0f);

    ImVec4 txtCol = sel ? acc.textOnAccent : pal.ink;
    ImVec4 valCol = sel ? acc.textOnAccent : pal.muted;
    ImFont* fL = sel && app.fontBold ? app.fontBold : (app.fontRegular ? app.fontRegular : ImGui::GetFont());
    ImFont* fV = app.fontBold ? app.fontBold : fL;
    float lSz = Sx(20.5f);

    ImVec2 ltSz = fL->CalcTextSizeA(lSz, FLT_MAX, 0.0f, leftLabel);
    dl->AddText(fL, lSz, ImVec2(pMin.x + Sx(16.0f), pMin.y + (h - ltSz.y) * 0.5f - Sx(0.5f)),
                ImGui::ColorConvertFloat4ToU32(txtCol), leftLabel);

    if (rightValue && rightValue[0]) {
        char vbuf[128];
        if (showArrows) std::snprintf(vbuf, sizeof(vbuf), "◀  %s  ▶", rightValue);
        else            std::snprintf(vbuf, sizeof(vbuf), "%s", rightValue);
        ImVec2 vtSz = fV->CalcTextSizeA(lSz, FLT_MAX, 0.0f, vbuf);
        dl->AddText(fV, lSz, ImVec2(pMax.x - vtSz.x - Sx(16.0f), pMin.y + (h - vtSz.y) * 0.5f - Sx(0.5f)),
                    ImGui::ColorConvertFloat4ToU32(valCol), vbuf);
    }
    return action;
}

void DrawLibrary(AppState& app) {
    const auto& str = S(app.lang);
    const BananaPalette pal = GetBananaPalette(app.theme);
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
            const int cols = 3;
            const float gapX = Sx(8.0f);
            const float gapY = Sx(8.0f);
            const float fullW = ImGui::GetContentRegionAvail().x;
            const float cardW = std::floor((fullW - gapX * (cols - 1)) / cols);
            const float cardH = Sx(106.0f);
            const float delSz = Sx(24.0f);
            const auto& acc = kAccents[app.accentIdx];
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImFont* fTitle = app.fontBold ? app.fontBold : (app.fontRegular ? app.fontRegular : ImGui::GetFont());
            ImFont* fDom = app.fontRegular ? app.fontRegular : ImGui::GetFont();

            for (size_t i = 0; i < app.bookmarks.size(); ++i) {
                int col = static_cast<int>(i % cols);
                if (col > 0) ImGui::SameLine(0.0f, gapX);
                else if (i > 0) ImGui::Dummy(ImVec2(0.0f, gapY - ImGui::GetStyle().ItemSpacing.y));

                ImGui::PushID(static_cast<int>(i));
                bool sel = (static_cast<int>(i) == app.libRowIdx);
                if (sel && scrollSel) ImGui::SetScrollHereY(0.5f);

                ImVec2 pos = ImGui::GetCursorScreenPos();
                ImVec2 pMax(pos.x + cardW, pos.y + cardH);

                // Delete 'X' hit test in top-right corner of card
                ImVec2 delMin(pMax.x - delSz - Sx(6.0f), pos.y + Sx(6.0f));
                ImVec2 delMax(delMin.x + delSz, delMin.y + delSz);

                bool clicked = ImGui::InvisibleButton("##bm_card", ImVec2(cardW, cardH));
                bool held = ImGui::IsItemActive();

                ImVec4 body = sel ? acc.color : pal.panelBody;
                ImVec4 band = sel ? MixColor(acc.color, ImVec4(1, 1, 1, 1), 0.24f) : pal.panelBand;
                ImVec4 low  = sel ? MixColor(acc.color, ImVec4(0, 0, 0, 1), 0.32f) : pal.panelLow;
                if (held) std::swap(band, low);

                DrawBananaBox(dl, pos, pMax, Sx(10.0f), band, body, low, pal.edge, pal.shadow, sel ? 2.3f : 2.0f);

                // Top-left Favicon + Top-right Remove button
                DrawFaviconAt(app, dl, app.bookmarks[i].url,
                              ImVec2(pos.x + Sx(10.0f), pos.y + Sx(10.0f)), Sx(28.0f));

                DrawBananaBox(dl, delMin, delMax, Sx(6.0f), pal.keyBand, pal.keyBody, pal.keyLow,
                              pal.edge, ImVec4(0, 0, 0, 0), 1.5f);
                ImVec2 xTs = fDom->CalcTextSizeA(Sx(13.5f), FLT_MAX, 0.0f, "✕");
                dl->AddText(fDom, Sx(13.5f),
                            ImVec2(delMin.x + (delSz - xTs.x) * 0.5f, delMin.y + (delSz - xTs.y) * 0.5f - Sx(0.5f)),
                            ImGui::ColorConvertFloat4ToU32(pal.ink), "✕");

                // Card Title + Domain
                ImU32 tCol = ImGui::ColorConvertFloat4ToU32(sel ? acc.textOnAccent : pal.ink);
                ImU32 dCol = ImGui::ColorConvertFloat4ToU32(sel ? acc.textOnAccent : pal.muted);
                std::string titleTxt = TruncateUtf8(app.bookmarks[i].title, 14);
                std::string domTxt = TruncateUtf8(ExtractDomain(app.bookmarks[i].url), 18);

                dl->PushClipRect(ImVec2(pos.x + Sx(8.0f), pos.y + Sx(42.0f)),
                                 ImVec2(pMax.x - Sx(8.0f), pMax.y - Sx(6.0f)), true);
                dl->AddText(fTitle, Sx(16.5f), ImVec2(pos.x + Sx(10.0f), pos.y + Sx(46.0f)), tCol, titleTxt.c_str());
                dl->AddText(fDom, Sx(13.5f), ImVec2(pos.x + Sx(10.0f), pos.y + Sx(72.0f)), dCol, domTxt.c_str());
                dl->PopClipRect();

                if (clicked) {
                    ImVec2 mp = ImGui::GetIO().MousePos;
                    if (mp.x >= delMin.x - Sx(4.0f) && mp.x <= delMax.x + Sx(4.0f) &&
                        mp.y >= delMin.y - Sx(4.0f) && mp.y <= delMax.y + Sx(4.0f)) {
                        removeIdx = static_cast<int>(i);
                    } else {
                        app.libRowIdx = static_cast<int>(i);
                        app.navigate(app.bookmarks[i].url);
                        app.mode = DeckMode::Keyboard;
                        app.typeToPage = true;
                    }
                }
                ImGui::PopID();
            }
            if (app.menuActivate && !app.bookmarks.empty()) {
                app.menuActivate = false;
                app.navigate(app.bookmarks[app.libRowIdx].url);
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
                ImU32 tCol = ImGui::ColorConvertFloat4ToU32(sel ? kAccents[app.accentIdx].textOnAccent : pal.ink);
                ImU32 dCol = ImGui::ColorConvertFloat4ToU32(sel ? kAccents[app.accentIdx].textOnAccent : pal.muted);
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
                if (d->failed) std::snprintf(rval, sizeof(rval), "ERRO");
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
    if (DrawBananaHintChip(app, "##lib_back", "B", (app.lang == Lang::PtBr) ? "Voltar" : "Back", footerH)) {
        app.mode = DeckMode::Keyboard;
    }
    if (!tab->url.empty()) {
        bool already = false;
        for (const auto& b : app.bookmarks) if (b.url == tab->url) { already = true; break; }
        if (!already) {
            ImGui::SameLine(0.0f, Sx(8.0f));
            if (DrawBananaHintChip(app, "##lib_addbm", "★", (app.lang == Lang::PtBr) ? "Salvar atual" : "Bookmark page", footerH)) {
                app.bookmarks.push_back({tab->title.empty() ? ExtractDomain(tab->url) : tab->title, tab->url});
                app.saveBookmarks();
            }
        }
    }
    if (itemCount > 0 && app.libSub != LibrarySubTab::Downloads) {
        float openW = Sx(114.0f);
        ImGui::SameLine(std::max(ImGui::GetCursorPosX() + Sx(8.0f), libRowMaxX - openW));
        if (DrawBananaHintChip(app, "##lib_open", "A", (app.lang == Lang::PtBr) ? "Abrir" : "Open", footerH, true)) {
            if (app.libSub == LibrarySubTab::Bookmarks && app.libRowIdx < static_cast<int>(app.bookmarks.size())) {
                app.navigate(app.bookmarks[app.libRowIdx].url);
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
    const bool pt = (app.lang == Lang::PtBr);
    const char* onTxt  = pt ? "Ligado" : "On";
    const char* offTxt = pt ? "Desligado" : "Off";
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

    // Level 1: BananaOS Root Category List
    if (!app.settingsInCategory) {
        constexpr int kCatTotal = 7;
        bool scrollSel = false;
        if (app.menuNavDelta != 0) {
            app.settingsCatIdx = (app.settingsCatIdx + app.menuNavDelta + kCatTotal) % kCatTotal;
            app.menuNavDelta = 0;
            scrollSel = true;
        }
        app.menuValDelta = 0;
        app.settingsCatIdx = std::clamp(app.settingsCatIdx, 0, kCatTotal - 1);

        DrawBananaMenuHeader(app, pt ? "Opções do Navegador" : "Browser Settings", app.settingsCatIdx + 1, kCatTotal);
        ImGui::Dummy(ImVec2(0, Sx(3.0f)));

        const float listH = std::max(Sx(100.0f), ImGui::GetContentRegionAvail().y - footerH - Sx(6.0f));
        ImGui::BeginChild("SettingsCats", ImVec2(0, listH), false);
        HandleTouchDragScroll(app, true, false);

        const char* catNames[kCatTotal] = {
            str.secBrowsing,
            str.secAppearance,
            str.secGeneral,
            str.secPrivacy,
            str.secControls,
            str.secAbout,
            str.exitBrowserBtn
        };
        const char* catRight[kCatTotal] = {"▶", "▶", "▶", "▶", "▶", kAppVersion, "✕"};

        int enterCat = -1;
        for (int i = 0; i < kCatTotal; ++i) {
            ImGui::PushID(500 + i);
            if (DrawBananaOptionRow(app, i, app.settingsCatIdx, "##cat_row", catNames[i], catRight[i], false, scrollSel) != 0) {
                enterCat = i;
            }
            ImGui::PopID();
        }
        if (app.menuActivate) {
            app.menuActivate = false;
            enterCat = app.settingsCatIdx;
        }
        ImGui::EndChild();

        const float rootMaxX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        if (DrawBananaHintChip(app, "##st_back_root", "B", pt ? "Voltar" : "Back", footerH)) {
            app.mode = DeckMode::Keyboard;
        }
        float openW = Sx(118.0f);
        ImGui::SameLine(std::max(ImGui::GetCursorPosX() + Sx(8.0f), rootMaxX - openW));
        if (DrawBananaHintChip(app, "##st_open_cat", "A", pt ? "Abrir" : "Open", footerH, true)) {
            enterCat = app.settingsCatIdx;
        }

        if (enterCat >= 0) {
            if (enterCat == 6) {
                app.running = false;
            } else {
                static const SettingsSection kSecMap[6] = {
                    SettingsSection::Browsing,
                    SettingsSection::Appearance,
                    SettingsSection::General,
                    SettingsSection::Privacy,
                    SettingsSection::Controls,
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

    // Level 2: Inside a BananaOS Settings Category ("Display & sound  01 / 11" -> "Volume  ◀ 50% ▶")
    struct MenuRowSpec {
        std::string label;
        std::string val;
        bool arrows = true;
        std::function<void(int dir)> onStep;
    };
    std::vector<MenuRowSpec> rows;
    const char* secTitle = str.secGeneral;

    if (app.settingsSec == SettingsSection::Browsing) {
        secTitle = str.secBrowsing;
        rows.push_back({str.startPageTitle, app.useStartPage ? onTxt : offTxt, true, [&](int) {
            app.useStartPage = !app.useStartPage;
            app.saveSettings();
        }});
        rows.push_back({str.modeLbl, app.mobileMode ? str.modeMobile : str.modeDesktop, true, [&](int) {
            app.mobileMode = !app.mobileMode;
            app.applySettingsToAllTabs(true);
            app.saveSettings();
        }});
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
        }});
        rows.push_back({str.liteModeTitle, app.liteMode ? onTxt : offTxt, true, [&](int) {
            app.liteMode = !app.liteMode;
            app.applyAdBlockState();
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView && !app.currentTab()->url.empty()) {
                webkit_web_view_reload(app.currentTab()->webView);
            }
        }});
        rows.push_back({str.imgOptTitle, app.limitImages ? onTxt : offTxt, true, [&](int) {
            app.limitImages = !app.limitImages;
            app.applyAdBlockState();
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView && !app.currentTab()->url.empty()) {
                webkit_web_view_reload(app.currentTab()->webView);
            }
        }});
        rows.push_back({pt ? "Limitar a 30 FPS" : "Cap at 30 FPS", app.cap30Fps ? onTxt : offTxt, true, [&](int) {
            app.cap30Fps = !app.cap30Fps;
            app.saveSettings();
        }});
        rows.push_back({str.aspectLbl, VideoAspectLabel(app.videoAspect, app.lang), true, [&](int dir) {
            int cur = static_cast<int>(app.videoAspect);
            app.videoAspect = static_cast<VideoAspect>((cur + dir + 4) % 4);
            app.saveSettings();
            app.applyVideoAspectToAllTabs();
        }});
        const char* engNames[4] = {"DuckDuckGo Lite", "DuckDuckGo", "Google", "Brave"};
        rows.push_back({str.searchLbl, engNames[static_cast<int>(app.searchEngine)], true, [&](int dir) {
            int cur = static_cast<int>(app.searchEngine);
            app.searchEngine = static_cast<SearchEngine>((cur + dir + 4) % 4);
            app.saveSettings();
        }});
        char zlbl[16];
        std::snprintf(zlbl, sizeof(zlbl), "%d%%", app.defaultZoomPct);
        rows.push_back({str.defaultZoomLbl, zlbl, true, [&](int dir) {
            static const int kZ[4] = {70, 80, 90, 100};
            int cur = 1;
            for (int i = 0; i < 4; ++i) if (app.defaultZoomPct == kZ[i]) cur = i;
            cur = (cur + dir + 4) % 4;
            app.queueZoomChange(kZ[cur], true);
        }});
    } else if (app.settingsSec == SettingsSection::Appearance) {
        secTitle = str.secAppearance;
        const char* thName = (app.theme == ThemeMode::ZenLight) ? str.themeLight
                           : ((app.theme == ThemeMode::PureBlack) ? str.themePureBlack : str.themeZenDark);
        rows.push_back({str.themeLbl, thName, true, [&](int dir) {
            int cur = static_cast<int>(app.theme);
            app.theme = static_cast<ThemeMode>((cur + dir + 3) % 3);
            app.themeDirty = true;
            app.saveSettings();
        }});
        const char* acName = pt ? kAccents[app.accentIdx].namePt : kAccents[app.accentIdx].nameEn;
        rows.push_back({str.accentLbl, acName, true, [&](int dir) {
            app.accentIdx = (app.accentIdx + dir + kAccentCount) % kAccentCount;
            app.themeDirty = true;
            app.saveSettings();
        }});
    } else if (app.settingsSec == SettingsSection::General) {
        secTitle = str.secGeneral;
        std::string profVal = app.userName.empty() ? std::string(str.profileNoName) : app.userName;
        rows.push_back({str.profileTitle, profVal, false, [&](int) {
            app.userNameBackup = app.userName;
            app.editingProfileName = true;
            app.typeToPage = false;
            app.mode = DeckMode::Keyboard;
        }});
        rows.push_back({str.languageLbl, (app.lang == Lang::PtBr) ? "Português (BR)" : "English", true, [&](int) {
            app.lang = (app.lang == Lang::PtBr) ? Lang::En : Lang::PtBr;
            app.applySettingsToAllTabs(false);
            app.saveSettings();
        }});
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
        }});
        rows.push_back({str.dtapWakeTitle, app.doubleTapWake ? onTxt : offTxt, true, [&](int) {
            app.doubleTapWake = !app.doubleTapWake;
            app.saveSettings();
        }});
        rows.push_back({pt ? "Monitor de desempenho" : "Performance monitor", app.showPerfMonitor ? onTxt : offTxt, true, [&](int) {
            app.showPerfMonitor = !app.showPerfMonitor;
            app.saveSettings();
        }});
        rows.push_back({pt ? "Resolução Web" : "Web Render Res", app.renderRes384 ? "384p (512x384)" : "480p (640x480)", true, [&](int) {
            app.renderRes384 = !app.renderRes384;
            app.saveSettings();
            app.applyWebRenderResolution(true);
        }});
        rows.push_back({pt ? "Modo 1 GB (RG DS+)" : "1 GB RAM Mode (RG DS+)", app.limitRam1Gb ? onTxt : offTxt, true, [&](int) {
            app.limitRam1Gb = !app.limitRam1Gb;
            app.saveSettings();
            app.applyRamLimitLive();
            if (app.limitRam1Gb) {
                app.showTopToast(pt ? "Modo 1 GB ativo (reinicie p/ economia máx.)"
                                    : "1 GB mode active (restart for max savings)", 2800);
            }
        }});
    } else if (app.settingsSec == SettingsSection::Privacy) {
        secTitle = str.secPrivacy;
        rows.push_back({str.adBlockTitle, app.adBlockEnabled ? onTxt : offTxt, true, [&](int) {
            app.adBlockEnabled = !app.adBlockEnabled;
            app.applyAdBlockState();
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView && !app.currentTab()->url.empty()) {
                webkit_web_view_reload(app.currentTab()->webView);
            }
        }});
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
            fs::remove_all(app.dataDir + "/webdata", ec);
            fs::remove_all(app.dataDir + "/webcache", ec);
            fs::remove(app.dataDir + "/webcache.tar", ec);
            fs::remove(app.dataDir + "/cookies.sqlite", ec);
            fs::remove(app.dataDir + "/cookies.sqlite-wal", ec);
            fs::remove(app.dataDir + "/cookies.sqlite-shm", ec);
            if (!app.liveDataDir.empty()) {
                std::ofstream marker(app.liveDataDir + "/.cleared", std::ios::trunc);
                marker << "1\n";
            }
            app.clearedToastUntil = SDL_GetTicks() + 2500;
        }});
    } else if (app.settingsSec == SettingsSection::Controls) {
        secTitle = str.secControls;
        rows.push_back({pt ? "Play / Pausar vídeo" : "Play / Pause video", "Y", false, nullptr});
        rows.push_back({pt ? "Tela Cheia" : "Toggle Fullscreen", "X", false, nullptr});
        rows.push_back({pt ? "Sair Tela Cheia / Voltar" : "Exit FS / Go Back", "B", false, nullptr});
        rows.push_back({pt ? "Avançar / Voltar 10s" : "Seek -10s / +10s", "◀ / ▶", false, nullptr});
        rows.push_back({pt ? "Rolar página" : "Scroll page", "▲ / ▼", false, nullptr});
        rows.push_back({pt ? "Trocar entre abas" : "Switch tabs", "L1 / R1", false, nullptr});
        rows.push_back({pt ? "Apagar tela inferior" : "Turn off bottom screen", "L2", false, nullptr});
        rows.push_back({pt ? "Proporção do vídeo" : "Cycle video aspect", "R2", false, nullptr});
        rows.push_back({pt ? "Sair do navegador" : "Exit browser", "SELECT", false, nullptr});
    } else {
        secTitle = str.secAbout;
        char wkVer[64], dispBuf[64], ramBuf[64];
        std::snprintf(wkVer, sizeof(wkVer), "WPE %u.%u.%u", webkit_get_major_version(), webkit_get_minor_version(), webkit_get_micro_version());
        std::snprintf(dispBuf, sizeof(dispBuf), "%dx%d (x2)", g_panelW, g_panelH);
        std::snprintf(ramBuf, sizeof(ramBuf), "%zu MB", app.totalRamMb);
        rows.push_back({"BananaBrowser", kAppVersion, false, nullptr});
        rows.push_back({"Engine", wkVer, false, nullptr});
        rows.push_back({"GPU", TruncateUtf8(app.glRendererStr, 26), false, nullptr});
        rows.push_back({pt ? "Painéis" : "Panels", dispBuf, false, nullptr});
        rows.push_back({"RAM", ramBuf, false, nullptr});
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

    DrawBananaMenuHeader(app, secTitle, app.settingsRowIdx + 1, nRows);
    ImGui::Dummy(ImVec2(0, Sx(3.0f)));

    const float listH = std::max(Sx(100.0f), ImGui::GetContentRegionAvail().y - footerH - Sx(6.0f));
    ImGui::BeginChild("SettingsRows", ImVec2(0, listH), false);
    HandleTouchDragScroll(app, true, false);

    for (int i = 0; i < nRows; ++i) {
        ImGui::PushID(800 + i);
        int dir = DrawBananaOptionRow(app, i, app.settingsRowIdx, "##opt_row",
                                      rows[i].label.c_str(), rows[i].val.c_str(), rows[i].arrows, scrollSel);
        if (dir != 0 && rows[i].onStep) {
            rows[i].onStep(dir);
            app.markBottomDirty(3);
        }
        ImGui::PopID();
    }
    ImGui::EndChild();

    // BananaOS Footer Strip: [B] Back  ...  [A] Change (matches BananaOS Screenshot 2!)
    const float subMaxX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    if (DrawBananaHintChip(app, "##st_back_cat", "B", pt ? "Voltar" : "Back", footerH)) {
        app.settingsInCategory = false;
    }
    if (nRows > 0 && rows[app.settingsRowIdx].onStep) {
        float chgW = Sx(126.0f);
        ImGui::SameLine(std::max(ImGui::GetCursorPosX() + Sx(8.0f), subMaxX - chgW));
        if (DrawBananaHintChip(app, "##st_chg", "A", pt ? "Alterar" : "Change", footerH, true)) {
            rows[app.settingsRowIdx].onStep(+1);
            app.markBottomDirty(3);
        }
    }
}

void DrawBottomScreen(AppState& app) {
    if (app.cinemaMode) return; // Skip bottom UI work completely while bottom screen is off!

    const auto& acc = kAccents[app.accentIdx];
    const BananaPalette pal = GetBananaPalette(app.theme);
    const bool dark = app.isDarkUi();

    ImVec2 winMin(static_cast<float>(g_panelW), 0.0f);
    ImVec2 winMax(static_cast<float>(g_panelW * 2), static_cast<float>(g_panelH));
    ImGui::SetNextWindowPos(winMin);
    ImGui::SetNextWindowSize(ImVec2(static_cast<float>(g_panelW), static_cast<float>(g_panelH)));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Sx(12.0f), Sx(10.0f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Sx(6.0f), Sx(5.0f)));

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground;
    ImGui::Begin("BottomScreen", nullptr, flags);

    ImDrawList* winDl = ImGui::GetWindowDrawList();
    DrawBananaScreenBackdrop(winDl, winMin, winMax, pal);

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
            (app.lang == Lang::PtBr) ? "Microfone: %s?" : "Microphone: %s?",
            TruncateUtf8(app.pendingPermOrigin, 24).c_str()
        );
        ImVec2 ts = ImGui::CalcTextSize(pMsg);
        winDl->PushClipRect(ImVec2(p.x + Sx(6.0f), p.y), ImVec2(p.x + textW - Sx(6.0f), p.y + permH), true);
        winDl->AddText(ImVec2(p.x + Sx(10.0f), p.y + (permH - ts.y) * 0.5f),
                       ImGui::ColorConvertFloat4ToU32(pal.ink), pMsg);
        winDl->PopClipRect();
        ImGui::Dummy(ImVec2(textW, permH));
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (DrawGlassButton(app, (app.lang == Lang::PtBr) ? "Permitir##perm_ok" : "Allow##perm_ok",
                            ImVec2(actW, permH), BtnStyle::Primary)) {
            app.resolvePermissionRequest(true);
        }
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (DrawGlassButton(app, (app.lang == Lang::PtBr) ? "Negar##perm_no" : "Deny##perm_no",
                            ImVec2(actW, permH), BtnStyle::Secondary)) {
            app.resolvePermissionRequest(false);
        }
    }

    if (app.mode == DeckMode::Keyboard) {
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
            webkit_web_view_reload(tab->webView);
        }
        ImGui::SameLine(0.0f, Sx(5.0f));

        const float rightGroupW = clearW + statusPillW + Sx(10.0f);
        const float urlW = std::max(Sx(110.0f), ImGui::GetContentRegionAvail().x - rightGroupW - Sx(5.0f));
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
                                      : ((app.lang == Lang::PtBr) ? "Digite URL ou pesquisa..." : "Type URL or search...");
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
                std::string rawLbl = app.tabs[i]->hibernated ? ("☾ " + app.tabs[i]->title) : app.tabs[i]->title;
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

            char perfLine[96] = "";
            float pillW = 0.0f;
            ImFont* fP = app.fontRegular ? app.fontRegular : ImGui::GetFont();
            const float pSz = Sx(14.5f);
            ImVec2 pts(0.0f, 0.0f);
            if (app.showPerfMonitor) {
                if (app.perf.gpuPct >= 0) {
                    std::snprintf(perfLine, sizeof(perfLine), "CPU %d%% GPU %d%% RAM %dM SD %d%%",
                                  app.perf.cpuPct, app.perf.gpuPct, app.perf.ramUsedMb, app.perf.sdPct);
                } else if (app.perf.gpuMhz > 0) {
                    std::snprintf(perfLine, sizeof(perfLine), "CPU %d%% GPU %dM RAM %dM SD %d%%",
                                  app.perf.cpuPct, app.perf.gpuMhz, app.perf.ramUsedMb, app.perf.sdPct);
                } else {
                    std::snprintf(perfLine, sizeof(perfLine), "CPU %d%% RAM %dM SD %d%%",
                                  app.perf.cpuPct, app.perf.ramUsedMb, app.perf.sdPct);
                }
                pts = fP->CalcTextSizeA(pSz, FLT_MAX, 0.0f, perfLine);
                const char* sampleMax = (app.perf.gpuPct >= 0 || app.perf.gpuMhz > 0)
                                            ? "CPU 100% GPU 100% RAM 999M SD 100%"
                                            : "CPU 100% RAM 999M SD 100%";
                float minPillW = fP->CalcTextSizeA(pSz, FLT_MAX, 0.0f, sampleMax).x + Sx(12.0f);
                pillW = std::max(pts.x + Sx(12.0f), minPillW);
            }

            const float rightReserve = gearW + (app.showPerfMonitor ? (pillW + Sx(12.0f)) : Sx(6.0f));
            const float leftTotalW = std::max(Sx(200.0f), availRow3 - rightReserve - Sx(4.0f)); // 1 gap of 4px
            const float halfLeftW = std::floor(leftTotalW * 0.5f);
            const float libW = halfLeftW;
            const float tpBtnW = leftTotalW - libW;

            if (DrawGlassButton(app, str.tabLibrary, ImVec2(libW, utilH), BtnStyle::Secondary)) {
                app.mode = DeckMode::Library;
                app.libRowIdx = 0;
            }
            ImGui::SameLine(0.0f, Sx(4.0f));
            const char* tpToggleLbl = app.trackpadMode ? str.tabKeyboard : "Trackpad";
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
    static const ImWchar kLatinExt[] = { 0x00A0, 0x00FF, 0 };
    builder.AddRanges(kLatinExt);
    builder.AddText("◀▶▲▼↻★⚙✕⌫⇧−+•…☾↓◈◎◆▣—≤≥");
    builder.BuildRanges(&ranges);

    auto firstExisting = [](std::initializer_list<const char*> paths) -> const char* {
        for (const char* p : paths) {
            if (p && fs::exists(p)) return p;
        }
        return nullptr;
    };

    const char* pixReg  = firstExisting({"./fonts/PixelifySans-Regular.ttf", "/usr/share/banana/rnds/fonts/PixelifySans-Regular.ttf"});
    const char* pixMed  = firstExisting({"./fonts/PixelifySans-Medium.ttf",  "/usr/share/banana/rnds/fonts/PixelifySans-Medium.ttf"});
    const char* dvReg   = firstExisting({"./fonts/DejaVuSans.ttf"});
    const char* dvBold  = firstExisting({"./fonts/DejaVuSans-Bold.ttf", "./fonts/DejaVuSans.ttf"});

    auto loadWithFallback = [&](const char* primary, const char* fallback, float primaryPx, float fallbackPx) -> ImFont* {
        if (primary) {
            ImFont* f = io.Fonts->AddFontFromFileTTF(primary, Sx(primaryPx), nullptr, ranges.Data);
            if (f && fallback) {
                ImFontConfig mcfg;
                mcfg.MergeMode = true;
                mcfg.PixelSnapH = true;
                io.Fonts->AddFontFromFileTTF(fallback, Sx(fallbackPx), &mcfg, ranges.Data);
            }
            if (f) return f;
        }
        if (fallback) {
            return io.Fonts->AddFontFromFileTTF(fallback, Sx(fallbackPx), nullptr, ranges.Data);
        }
        return nullptr;
    };

    app.fontRegular = loadWithFallback(pixReg, dvReg, 19.0f, 17.0f);
    app.fontBold    = loadWithFallback(pixMed ? pixMed : pixReg, dvBold, 21.0f, 19.0f);
    app.fontKeys    = loadWithFallback(pixMed ? pixMed : pixReg, dvBold, 27.5f, 24.5f);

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
    bool headlessTest = (argc > 1 && std::strcmp(argv[1], "--headless-test") == 0);
    if (headlessTest) {
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        std::setvbuf(stderr, nullptr, _IONBF, 0);
    }
    std::fprintf(stderr, "[banana] BananaBrowser %s starting...\n", kAppVersion);

    wpe_loader_init("libWPEBackend-fdo-1.0.so.1");

    AppState app;
    app.dataDir = "./userdata";
    app.favDir = "./userdata/favicons";
    app.downloadDir = fs::exists("/data") ? "/data/Downloads" : "./userdata/downloads";
    app.loadSettings();

    // Stage SQLite cookies & webdata in RAM (/tmp/banana-live-data) when provided by launch.sh to eliminate FAT32 microSD fsync() stalls!
    const char* liveDataEnv = (!headlessTest) ? std::getenv("BANANA_LIVE_DATA_DIR") : nullptr;
    if (liveDataEnv && liveDataEnv[0] != '\0') {
        app.liveDataDir = liveDataEnv;
    }
    std::string storageBaseDir = app.liveDataDir.empty() ? app.dataDir : app.liveDataDir;
    std::string webDataDir = storageBaseDir + "/webdata";
    std::string cookiesDbPath = storageBaseDir + "/cookies.sqlite";
    const char* xdgCacheEnv = (!headlessTest) ? std::getenv("XDG_CACHE_HOME") : nullptr;
    std::string webCacheDir = std::string((xdgCacheEnv && xdgCacheEnv[0]) ? xdgCacheEnv : "/tmp/banana-browser-cache") + "/webcache";
    fs::create_directories(webDataDir);
    fs::create_directories(webCacheDir);
    if (!headlessTest) {
        if (!app.liveDataDir.empty()) {
            std::error_code ec;
            fs::remove_all(app.dataDir + "/webcache", ec);
        }
        app.cpuBoost.init();
    }

    auto initWebContext = [&]() {
        // Adaptive MemoryPressureSettings: keeps long YouTube live streams & Discord well within RAM budget (or strict 1 GB RG DS+ mode!)
        app.totalRamMb = GetTotalRamMb();
        app.configureWebKitMemoryPressure();

        app.networkSession = webkit_network_session_new(webDataDir.c_str(), webCacheDir.c_str());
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
        webkit_web_context_set_cache_model(
            app.webContext,
            ((app.totalRamMb <= 1536) || app.limitRam1Gb) ? WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER : WEBKIT_CACHE_MODEL_WEB_BROWSER
        );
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
        app.baseUxScript = webkit_user_script_new(
            kBaseUxJs, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END, nullptr, nullptr
        );
        app.liteModeStyle = webkit_user_style_sheet_new(
            kLiteModeCss, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
            WEBKIT_USER_STYLE_LEVEL_USER, nullptr, nullptr
        );
        app.imageOptScript = webkit_user_script_new(
            kImageOptJs, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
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
            kAdBlockCss, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
            WEBKIT_USER_STYLE_LEVEL_USER, nullptr, nullptr
        );
        app.adBlockScript = webkit_user_script_new(
            kAdBlockJs, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_END, kYtAllowList, nullptr
        );
        app.filterStore = webkit_user_content_filter_store_new((app.dataDir + "/filters").c_str());
        GBytes* ruleBytes = g_bytes_new_static(kAdBlockRulesJson, std::strlen(kAdBlockRulesJson));
        webkit_user_content_filter_store_save(
            app.filterStore, "banana-adblock-015", ruleBytes, nullptr,
            +[](GObject* src, GAsyncResult* res, gpointer ud) {
                auto* a = static_cast<AppState*>(ud);
                GError* err = nullptr;
                WebKitUserContentFilter* flt = webkit_user_content_filter_store_save_finish(
                    WEBKIT_USER_CONTENT_FILTER_STORE(src), res, &err
                );
                if (flt) {
                    a->adBlockFilter = flt;
                    a->applyAdBlockState();
                    std::fprintf(stderr, "[adblock] Native WebKit filter %s compiled and active.\n", kAppVersion);
                } else if (err) {
                    std::fprintf(stderr, "[adblock] Filter compile warning: %s\n", err->message);
                    g_error_free(err);
                }
            },
            &app
        );
        g_bytes_unref(ruleBytes);
        static const char* kLowRamFilterJson = R"JSON([
            {"trigger":{"url-filter":".*\\.woff2?"},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*\\.ttf"},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*\\.otf"},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*\\.gif"},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*storyboard.*"},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*youtubei/v1/log_event.*"},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*ptracking.*"},"action":{"type":"block"}},
            {"trigger":{"url-filter":".*api/stats/qoe.*"},"action":{"type":"block"}}
        ])JSON";
        GBytes* lowRamBytes = g_bytes_new_static(kLowRamFilterJson, std::strlen(kLowRamFilterJson));
        webkit_user_content_filter_store_save(
            app.filterStore, "banana-lowram-001", lowRamBytes, nullptr,
            +[](GObject* src, GAsyncResult* res, gpointer ud) {
                auto* a = static_cast<AppState*>(ud);
                GError* err = nullptr;
                WebKitUserContentFilter* flt = webkit_user_content_filter_store_save_finish(
                    WEBKIT_USER_CONTENT_FILTER_STORE(src), res, &err
                );
                if (flt) {
                    a->lowRamFilter = flt;
                    a->applyAdBlockState();
                } else if (err) {
                    g_error_free(err);
                }
            },
            &app
        );
        g_bytes_unref(lowRamBytes);
        app.applyAdBlockState();

        app.soupSession = soup_session_new();
        app.loadLocalAvatar();
        app.loadBookmarks();
        app.loadHistory();
        const bool lowRamBoot = (app.totalRamMb <= 1536) || app.limitRam1Gb;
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
        const char* testUrl = (argc > 2 && argv[2][0]) ? argv[2] : "https://lite.duckduckgo.com";
        std::fprintf(stderr, "[test] Running headless WPE WebKit %s self-test on %s...\n", kAppVersion, testUrl);
        app.hasGl = false;
        WebTab* t = app.newTab(testUrl);
        int finishedWait = 0;
        for (int i = 0; i < 4000; ++i) {
            for (int gi = 0; gi < 8 && g_main_context_iteration(nullptr, FALSE); ++gi) {}
            if (t->needsFrameComplete) {
                t->needsFrameComplete = false;
                wpe_view_backend_exportable_fdo_dispatch_frame_complete(t->exportable);
            }
            if (t->loadFinished) {
                finishedWait++;
                if (finishedWait > 150 && t->framesReceived >= 2) break;
                if (finishedWait > 600) break;
            }
            usleep(10000);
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
        return (t->loadFinished && t->framesReceived > 0 && nonWhite > 1000) ? 0 : 2;
    }

    // Prevent SDL2 from synthesizing stretched 1280x480 mouse/touch events from raw touchscreens (we poll calibrated dual-panel evdev directly!)
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    // Dynamic resolution detection (RG DS 1280x480, RG DS+ higher 4:3 panels)
    SDL_Rect dispRect{};
    if (SDL_GetDisplayBounds(0, &dispRect) == 0 && dispRect.w >= 640 && dispRect.h >= 480) {
        g_totalW = dispRect.w;
        g_panelH = dispRect.h;
        g_panelW = dispRect.w / 2;
        g_uiScale = static_cast<float>(g_panelH) / 480.0f;
    }
    app.applyWebRenderResolution(false);
    app.cursorX = g_panelW * 0.5f;
    app.cursorY = g_panelH * 0.5f;
    std::fprintf(stderr, "[display] Dynamic geometry: total=%dx%d panel=%dx%d web=%dx%d uiScale=%.2f\n",
                 g_totalW, g_panelH, g_panelW, g_panelH, g_webW, g_webH, g_uiScale);

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    SDL_Window* window = SDL_CreateWindow(
        "BananaBrowser",
        SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
        g_totalW, g_panelH,
        SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN
    );
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    SDL_GLContext gl_context = SDL_GL_CreateContext(window);
    if (!gl_context) {
        std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_GL_MakeCurrent(window, gl_context);
    SDL_GL_SetSwapInterval(1);

    const char* glVendor = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
    const char* glRenderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* glExts = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    g_hasBgraExt = (glExts && std::strstr(glExts, "GL_EXT_texture_format_BGRA8888") != nullptr);
    if (glRenderer) app.glRendererStr = glRenderer;
    std::fprintf(stderr, "[gl] Vendor=%s | Renderer=%s | BGRA_EXT=%d\n",
                 glVendor ? glVendor : "?", glRenderer ? glRenderer : "?", g_hasBgraExt ? 1 : 0);

    EGLDisplay eglDpy = eglGetCurrentDisplay();
    const char* eglExts = (eglDpy != EGL_NO_DISPLAY) ? eglQueryString(eglDpy, EGL_EXTENSIONS) : nullptr;
    std::fprintf(stderr, "[egl] WL_bind=%d | dmabuf_import=%d\n",
                 (eglExts && std::strstr(eglExts, "EGL_WL_bind_wayland_display")) ? 1 : 0,
                 (eglExts && std::strstr(eglExts, "EGL_EXT_image_dma_buf_import")) ? 1 : 0);

    g_glEGLImageTargetTexture2DOES = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
        eglGetProcAddress("glEGLImageTargetTexture2DOES")
    );
    const char* forceSw = std::getenv("BANANA_FORCE_SW");
    if ((!forceSw || forceSw[0] != '1') &&
        eglDpy != EGL_NO_DISPLAY &&
        g_glEGLImageTargetTexture2DOES != nullptr &&
        wpe_fdo_initialize_for_egl_display(eglDpy)) {
        app.useEgl = true;
        setenv("BANANA_USE_HW_GPU", "1", 1);
        std::fprintf(stderr, "[wpe] Hardware EGL/DMA-BUF zero-copy mode ENABLED!\n");
    } else {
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
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    LoadFonts(app);
    ApplyBananaTheme(app.theme, app.accentIdx);

    ImGui_ImplSDL2_InitForOpenGL(window, gl_context);
    ImGui_ImplOpenGL3_Init("#version 100");

    // Allocate bottom-screen GPU texture cache (avoids 60Hz Liquid Glass ImGui redraw when bottom screen is static!)
    glGenTextures(1, &app.bottomCacheTex);
    glBindTexture(GL_TEXTURE_2D, app.bottomCacheTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_panelW, g_panelH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);

    std::vector<TouchDevice> touchDevs = OpenTouchDevices();

    app.clockStr = GetClockText();
    app.battery = ReadBatteryStatus();
    app.lastSysPollMs = SDL_GetTicks();
    app.lastActivityMs = SDL_GetTicks();
    app.lastBottomTouchMs = SDL_GetTicks();
    app.restoreSessionOrDefault();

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

        // Update live performance monitor (CPU, GPU, RAM, SD) + enforce strict 1 GB RG DS+ ceiling (even in cinemaMode!)
        const bool enforceLowRam = (app.totalRamMb <= 1536) || app.limitRam1Gb;
        const bool wantPerfPoll = (app.showPerfMonitor && !app.cinemaMode) || enforceLowRam;
        const uint32_t perfIntervalMs = (app.showPerfMonitor && !app.cinemaMode) ? 1000u : 3000u;
        if (wantPerfPoll && (now - app.lastPerfPollMs >= perfIntervalMs)) {
            app.lastPerfPollMs = now;
            app.perf.poll(now, enforceLowRam);
            if (app.showPerfMonitor && !app.cinemaMode && app.mode == DeckMode::Keyboard) app.markBottomDirty(1);

            if (enforceLowRam) {
                static uint32_t lastTrimMs = 0;
                static uint32_t lastWarnMs = 0;
                if (app.perf.browserRamMb >= 560 && app.dataManager && (now - lastTrimMs >= 10000)) {
                    lastTrimMs = now;
                    malloc_trim(0);
                    webkit_website_data_manager_clear(
                        app.dataManager,
                        static_cast<WebKitWebsiteDataTypes>(WEBKIT_WEBSITE_DATA_MEMORY_CACHE | WEBKIT_WEBSITE_DATA_DISK_CACHE),
                        0, nullptr, nullptr, nullptr
                    );
                }
                if (app.perf.browserRamMb > 780 && (now - lastWarnMs >= 30000)) {
                    lastWarnMs = now;
                    char msg[96];
                    std::snprintf(
                        msg, sizeof(msg),
                        (app.lang == Lang::PtBr) ? "RAM alta (%d MB) — site pesado para 1 GB" : "High RAM (%d MB) — heavy site for 1 GB",
                        app.perf.browserRamMb
                    );
                    app.showTopToast(msg, 2800);
                }
            }
        }

        // Keep URL / profile-name block cursor blinking smoothly while cached bottom screen is idle
        if (!app.cinemaMode && app.mode == DeckMode::Keyboard && (!app.typeToPage || app.editingProfileName)) {
            static uint32_t lastBlinkPhase = 0;
            uint32_t blinkPhase = now / 520u;
            if (blinkPhase != lastBlinkPhase) {
                lastBlinkPhase = blinkPhase;
                app.markBottomDirty(1);
            }
        }

        // Apply async webcache trim requested by background size scan (keeps SD I/O off the main render loop!)
        static std::atomic<bool> cacheCheckInFlight{false};
        static std::atomic<bool> cacheTrimRequested{false};
        if (cacheTrimRequested.exchange(false) && app.dataManager) {
            webkit_website_data_manager_clear(
                app.dataManager,
                static_cast<WebKitWebsiteDataTypes>(WEBKIT_WEBSITE_DATA_DISK_CACHE | WEBKIT_WEBSITE_DATA_MEMORY_CACHE),
                0, nullptr, nullptr, nullptr
            );
        }

        // Update clock, battery, background tab hibernation & async webcache cap every 10 seconds
        if (now - app.lastSysPollMs >= 10000) {
            app.lastSysPollMs = now;
            app.clockStr = GetClockText();
            app.battery = ReadBatteryStatus();
            app.hibernateInactiveTabs();
            app.markBottomDirty(2);

            // Prevent webcache from growing unbounded (>16 MB in 1 GB mode, >120 MB in 3 GB mode) without blocking UI thread
            static uint32_t lastCacheCheckMs = 0;
            if (app.dataManager && (now - lastCacheCheckMs >= 60000) && !cacheCheckInFlight.exchange(true)) {
                lastCacheCheckMs = now;
                std::string dirCopy = webCacheDir;
                uint64_t maxCacheBytes = ((app.totalRamMb <= 1536) || app.limitRam1Gb)
                                             ? (16ULL * 1024ULL * 1024ULL)
                                             : (120ULL * 1024ULL * 1024ULL);
                std::thread([dirCopy, maxCacheBytes]() {
                    uint64_t cacheBytes = 0;
                    std::error_code ec;
                    for (const auto& entry : fs::recursive_directory_iterator(dirCopy, fs::directory_options::skip_permission_denied, ec)) {
                        if (entry.is_regular_file(ec)) cacheBytes += entry.file_size(ec);
                    }
                    if (cacheBytes > maxCacheBytes) {
                        std::fprintf(stderr, "[mem] RAM webcache reached %.1f MB — trimming via WebsiteDataManager.\n",
                                     static_cast<double>(cacheBytes) / (1024.0 * 1024.0));
                        cacheTrimRequested.store(true);
                    }
                    cacheCheckInFlight.store(false);
                }).detach();
            }
        }

        // Apply debounced zoom, auto-sleep bottom screen & smart temporary CPU boost while loading
        WebTab* curTab = app.currentTab();
        app.cpuBoost.update(curTab->loading || curTab->startPageLoading, now);
        if (app.bottomAutoOffSec > 0 && !app.cinemaMode && !app.editingProfileName &&
            (now - app.lastBottomTouchMs >= static_cast<uint32_t>(app.bottomAutoOffSec) * 1000u)) {
            app.setCinemaMode(true);
        }
        if (curTab->zoomDirty && now >= curTab->zoomApplyAtMs) {
            curTab->zoomDirty = false;
            if (!app.isFullscreen && curTab->webView) {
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

        // Smartphone kinetic momentum scrolling on top screen (locked to the pane where the swipe started!)
        if (!app.topTouchActive && (std::abs(app.scrollVelX) > 0.6f || std::abs(app.scrollVelY) > 0.6f)) {
            app.dispatchSmoothScroll(app.scrollVelX, app.scrollVelY, app.pendingScrollX, app.pendingScrollY);
            app.scrollVelX *= 0.91f;
            app.scrollVelY *= 0.91f;
            if (std::abs(app.scrollVelX) <= 0.6f) app.scrollVelX = 0.0f;
            if (std::abs(app.scrollVelY) <= 0.6f) app.scrollVelY = 0.0f;
            app.lastActivityMs = now;
        }

        // Left Analog Stick -> Top-screen virtual cursor (essential for RG DS+ non-touch top screen!)
        {
            static uint32_t lastStickMs = 0;
            float dtSec = (lastStickMs > 0 && now > lastStickMs)
                              ? std::min(0.05f, static_cast<float>(now - lastStickMs) / 1000.0f)
                              : 0.016f;
            lastStickMs = now;

            int ax = 0, ay = 0;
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

            constexpr float kDead = 5500.0f;
            float mag = std::hypot(static_cast<float>(ax), static_cast<float>(ay));
            if (mag > kDead) {
                float norm = std::clamp((mag - kDead) / (32767.0f - kDead), 0.0f, 1.0f);
                float curved = norm * (0.35f + 0.65f * norm);
                float speed = 560.0f * g_uiScale;
                float vx = (static_cast<float>(ax) / mag) * curved * speed;
                float vy = (static_cast<float>(ay) / mag) * curved * speed;
                DispatchTopCursorMove(app, app.cursorX + vx * dtSec, app.cursorY + vy * dtSec);
            }
        }

        // Check L2 (Cinema Mode) and R2 (Video Aspect Ratio cycle) analog triggers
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
            MarkUserActivity(app);
            app.markBottomDirty(4);
            if (event.type == SDL_CONTROLLERBUTTONDOWN || event.type == SDL_JOYBUTTONDOWN ||
                event.type == SDL_JOYHATMOTION || event.type == SDL_KEYDOWN || event.type == SDL_MOUSEBUTTONDOWN) {
                app.cpuBoost.touchBoost(now);
            }
            ImGui_ImplSDL2_ProcessEvent(&event);
            if (event.type == SDL_QUIT) {
                app.running = false;
            } else if (event.type == SDL_KEYDOWN) {
                if (event.key.keysym.sym == SDLK_ESCAPE) app.running = false;
            } else if (event.type == SDL_CONTROLLERBUTTONDOWN) {
                std::fprintf(stderr, "[pad] controller btn=%d\n", static_cast<int>(event.cbutton.button));
                const bool inMenu = !app.cinemaMode && (app.mode == DeckMode::Settings || app.mode == DeckMode::Library);
                const bool typingKb = !app.cinemaMode && (app.mode == DeckMode::Keyboard) && (!app.typeToPage || app.editingProfileName);
                switch (event.cbutton.button) {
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
                        if (inMenu) app.menuActivate = true;
                        break;
                    case SDL_CONTROLLER_BUTTON_Y:
                        if (typingKb) {
                            TriggerBananaKey(app, "SPACE", " ");
                        } else if (!inMenu) {
                            app.runPageJs(
                                "(()=>{var v=document.querySelector('video');if(!v)return;if(v.paused)v.play();else v.pause();})();"
                            );
                        }
                        break;
                    case SDL_CONTROLLER_BUTTON_X:
                        if (typingKb) {
                            app.shiftOn = !app.shiftOn;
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
                            app.mode = DeckMode::Settings;
                            app.settingsInCategory = true;
                        } else if (typingKb) {
                            app.typeToPage = true;
                        } else if (app.isFullscreen) {
                            app.exitFullscreenNow();
                        } else if (app.currentTab()->webView && webkit_web_view_can_go_back(app.currentTab()->webView)) {
                            webkit_web_view_go_back(app.currentTab()->webView);
                        }
                        break;
                    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
                        if (inMenu) app.menuValDelta = -1;
                        else app.runPageJs("(()=>{var v=document.querySelector('video');if(v)v.currentTime=Math.max(0,v.currentTime-10);})();");
                        break;
                    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
                        if (inMenu) app.menuValDelta = +1;
                        else app.runPageJs("(()=>{var v=document.querySelector('video');if(v)v.currentTime=Math.min(v.duration||1e9,v.currentTime+10);})();");
                        break;
                    case SDL_CONTROLLER_BUTTON_DPAD_UP:
                        if (inMenu) app.menuNavDelta = -1;
                        else app.dispatchSmoothScroll(0.0, 120.0);
                        break;
                    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
                        if (inMenu) app.menuNavDelta = +1;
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
            } else if (event.type == SDL_CONTROLLERBUTTONUP) {
                if (event.cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSTICK) {
                    DispatchTopCursorClick(app, false, 1);
                }
            } else if (event.type == SDL_JOYBUTTONDOWN && !isManagedController[event.jbutton.which]) {
                // Direct fallback for BananaOS retrogame_joypad (Anbernic RG DS layout)
                const bool inMenu = !app.cinemaMode && (app.mode == DeckMode::Settings || app.mode == DeckMode::Library);
                const bool typingKb = !app.cinemaMode && (app.mode == DeckMode::Keyboard) && (!app.typeToPage || app.editingProfileName);
                switch (event.jbutton.button) {
                    case 0: // B (BTN_SOUTH)
                        if (inMenu) app.menuBack = true;
                        else if (app.editingProfileName) {
                            app.userName = app.userNameBackup;
                            app.editingProfileName = false;
                            app.mode = DeckMode::Settings;
                            app.settingsInCategory = true;
                        } else if (typingKb) app.typeToPage = true;
                        else if (app.isFullscreen) app.exitFullscreenNow();
                        else if (app.currentTab()->webView && webkit_web_view_can_go_back(app.currentTab()->webView)) {
                            webkit_web_view_go_back(app.currentTab()->webView);
                        }
                        break;
                    case 1: // A (BTN_EAST)
                        if (inMenu) app.menuActivate = true;
                        break;
                    case 2: // X (BTN_NORTH)
                        if (typingKb) app.shiftOn = !app.shiftOn;
                        else if (!inMenu) app.toggleFullscreenNow();
                        break;
                    case 3: // Y (BTN_WEST)
                        if (typingKb) TriggerBananaKey(app, "SPACE", " ");
                        else if (!inMenu) app.runPageJs("(()=>{var v=document.querySelector('video');if(!v)return;if(v.paused)v.play();else v.pause();})();");
                        break;
                    case 4: // L1
                        app.switchTabTo(app.activeTabIdx - 1);
                        break;
                    case 5: // R1
                        app.switchTabTo(app.activeTabIdx + 1);
                        break;
                    case 6: // L2
                        app.setCinemaMode(!app.cinemaMode);
                        break;
                    case 7: // R2
                        app.cycleVideoAspect();
                        break;
                    case 8: // SELECT
                        app.running = false;
                        break;
                    case 9: // START
                        if (app.editingProfileName) TriggerBananaKey(app, "DONE", "");
                        else if (!app.cinemaMode) {
                            app.mode = (app.mode == DeckMode::Settings) ? DeckMode::Keyboard : DeckMode::Settings;
                            app.settingsInCategory = false;
                        }
                        break;
                    default:
                        break;
                }
            } else if (event.type == SDL_JOYHATMOTION && !isManagedController[event.jhat.which]) {
                const bool inMenu = !app.cinemaMode && (app.mode == DeckMode::Settings || app.mode == DeckMode::Library);
                Uint8 hv = event.jhat.value;
                if (hv & SDL_HAT_UP) { if (inMenu) app.menuNavDelta = -1; else app.dispatchSmoothScroll(0.0, 120.0); }
                else if (hv & SDL_HAT_DOWN) { if (inMenu) app.menuNavDelta = +1; else app.dispatchSmoothScroll(0.0, -120.0); }
                else if (hv & SDL_HAT_LEFT) { if (inMenu) app.menuValDelta = -1; else app.runPageJs("(()=>{var v=document.querySelector('video');if(v)v.currentTime=Math.max(0,v.currentTime-10);})();"); }
                else if (hv & SDL_HAT_RIGHT) { if (inMenu) app.menuValDelta = +1; else app.runPageJs("(()=>{var v=document.querySelector('video');if(v)v.currentTime=Math.min(v.duration||1e9,v.currentTime+10);})();"); }
            }
        }

        // Smart frame-rate pacing:
        // - Optional 30 FPS cap (33ms): paces both display swap & WebKit frame_complete while keeping touch polling responsive
        // - Otherwise 60fps on new web frames / recent touch, ~22fps while loading, ~8fps when idle
        const bool bottomTouchHeld = io.MouseDown[0] || ImGui::IsMouseReleased(0);
        if (app.cap30Fps && !bottomTouchHeld && (now - lastRenderMs < 32u)) {
            SDL_Delay(8);
            continue;
        }
        bool hasNewWebFrame = curTab->texDirty || curTab->eglImgDirty;
        bool isActivelyLoading = curTab->loading || curTab->startPageLoading;
        bool recentTouch = (now - app.lastActivityMs <= 220) || (now < app.topToastUntil) || (now < app.volHudUntil);
        if (!hasNewWebFrame && !recentTouch) {
            uint32_t minIntervalMs = isActivelyLoading ? 44u : ((now - app.lastActivityMs > 600) ? 120u : 16u);
            if (minIntervalMs > 16u && (now - lastRenderMs < minIntervalMs)) {
                SDL_Delay(12);
                continue;
            }
        }
        lastRenderMs = now;

        app.uploadPendingFavicons();

        // Apply any queued theme/accent change cleanly outside ImGui PushStyleColor scopes!
        if (app.themeDirty) {
            ApplyBananaTheme(app.theme, app.accentIdx);
            app.themeDirty = false;
            app.markBottomDirty(3);
        }

        int winW = g_totalW, winH = g_panelH;
        SDL_GetWindowSize(window, &winW, &winH);

        if (app.clearedToastUntil > 0 && now >= app.clearedToastUntil) {
            app.clearedToastUntil = 0;
            app.markBottomDirty(2);
        }

        const bool renderBottomLive = !app.cinemaMode &&
            (!app.bottomCacheValid || app.bottomDirtyFrames > 0 || bottomTouchHeld || (now < app.clearedToastUntil));

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();

        DrawTopScreen(app);
        if (renderBottomLive) {
            DrawBottomScreen(app);
        } else if (!app.cinemaMode && app.bottomCacheTex) {
            ImGui::GetBackgroundDrawList()->AddImage(
                static_cast<ImTextureID>(app.bottomCacheTex),
                ImVec2(static_cast<float>(g_panelW), 0.0f),
                ImVec2(static_cast<float>(g_totalW), static_cast<float>(g_panelH)),
                ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f)
            );
        }

        ImGui::Render();
        glViewport(0, 0, winW, winH);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        if (renderBottomLive && app.bottomCacheTex && winW == g_totalW && winH == g_panelH) {
            glBindTexture(GL_TEXTURE_2D, app.bottomCacheTex);
            glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, g_panelW, 0, g_panelW, g_panelH);
            glBindTexture(GL_TEXTURE_2D, 0);
            app.bottomCacheValid = true;
            if (app.bottomDirtyFrames > 0) app.bottomDirtyFrames--;
        }

        // Flush GPU work & release WPE frame_complete BEFORE SDL_GL_SwapWindow blocks on VSync (full parallel pipeline!)
        glFlush();
        for (WebTab* t : app.tabs) {
            if (t->needsFrameComplete && t->exportable) {
                t->needsFrameComplete = false;
                wpe_view_backend_exportable_fdo_dispatch_frame_complete(t->exportable);
            }
        }
        SDL_GL_SwapWindow(window);
    }

    app.volMon.close();
    app.cpuBoost.restore();
    if (app.cinemaMode) SetBottomBacklightPower(true);
    app.saveSession();

    for (auto& td : touchDevs) {
        if (td.fd >= 0) ::close(td.fd);
    }
    for (SDL_GameController* pad : pads) {
        if (pad) SDL_GameControllerClose(pad);
    }
    for (SDL_Joystick* joy : rawJoys) {
        if (joy) SDL_JoystickClose(joy);
    }

    if (app.soupSession) soup_session_abort(app.soupSession);

    for (WebTab* t : app.tabs) {
        if (t->pendingEglImg) {
            wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(t->exportable, t->pendingEglImg);
            t->pendingEglImg = nullptr;
        }
        if (t->currentEglImg) {
            wpe_view_backend_exportable_fdo_egl_dispatch_release_exported_image(t->exportable, t->currentEglImg);
            t->currentEglImg = nullptr;
        }
        if (t->webView) g_object_unref(t->webView);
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
    if (app.bottomCacheTex) glDeleteTextures(1, &app.bottomCacheTex);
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

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(gl_context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
