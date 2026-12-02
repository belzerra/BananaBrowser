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
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

constexpr const char* kAppVersion = "0.1.4";

// Dynamic dual-panel geometry (auto-adapts to RG DS 640x480 and RG DS+ higher 4:3 panels)
int g_panelW = 640;
int g_panelH = 480;
int g_totalW = 1280;
float g_uiScale = 1.0f;
constexpr int kFavSize = 24;
constexpr int kAvatarSize = 64;

inline float Sx(float v) { return v * g_uiScale; }

inline void EvalJs(WebKitWebView* view, const char* js) {
    if (!view || !js) return;
    webkit_web_view_evaluate_javascript(view, js, -1, nullptr, nullptr, nullptr, nullptr, nullptr);
}

// Upstream WPE WebKit 2.48 Mobile & Desktop UAs (honest AppleWebKit/605.1.15 for Cloudflare + avoids iOS 18 Safari JS path on m.youtube.com)
constexpr const char* kMobileUserAgent =
    "Mozilla/5.0 (Linux; Android 14) AppleWebKit/605.1.15 "
    "(KHTML, like Gecko) Version/60.5 Mobile Safari/605.1.15";

constexpr const char* kDesktopUserAgent =
    "Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/605.1.15 "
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
  {"trigger":{"url-filter":".*youtube\\.com/get_midroll_.*"},"action":{"type":"block"}}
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
          if (!v.muted) v.__bananaAdMuted = true;
          v.muted = true;
          if (isFinite(v.duration) && v.duration > 0 && v.currentTime < v.duration - 0.2) {
            v.currentTime = v.duration;
          }
        }
      } else if (v && v.__bananaAdMuted) {
        v.__bananaAdMuted = false;
        v.muted = false;
      }
    }, 450);
  }
})();
)JS";

// Optional Performance / Lite Mode CSS (great for Discord & 1GB RG DS+)
constexpr const char* kLiteModeCss = R"CSS(
  *, *::before, *::after {
    backdrop-filter: none !important;
    -webkit-backdrop-filter: none !important;
    animation-duration: 0.001ms !important;
    animation-iteration-count: 1 !important;
    transition-duration: 0.001ms !important;
    scroll-behavior: auto !important;
  }
  div, section, article, aside, nav, header, footer {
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
  function tryGrab() {
    if (!window.webkit || !window.webkit.messageHandlers || !window.webkit.messageHandlers.bananaAvatar) return;
    var sels = [
      'img[src*="lh3.googleusercontent.com/ogw/"]',
      'a[aria-label*="Google"] img[src*="googleusercontent.com"]',
      'img.gb_q[src*="googleusercontent.com"]',
      'img.gb_p[src*="googleusercontent.com"]',
      'ytm-topbar-menu-button-renderer img[src*="googleusercontent.com"]',
      '#avatar-btn img[src*="googleusercontent.com"]'
    ];
    for (var i = 0; i < sels.length; i++) {
      var img = document.querySelector(sels[i]);
      if (img && img.src && img.src.indexOf('https://') === 0) {
        window.webkit.messageHandlers.bananaAvatar.postMessage(img.src);
        return true;
      }
    }
    return false;
  }
  if (!tryGrab()) {
    setTimeout(tryGrab, 1800);
    setTimeout(tryGrab, 4500);
  }
})();
)JS";

// Lightweight 4K Image Resolution Limiter (zero CPU canvas re-encoding! Only lazy-load + srcset/CDN downsizing)
constexpr const char* kImageOptJs = R"JS(
(function() {
  var h = location.hostname || '';
  if (h.indexOf('cloudflare.com') !== -1 || h.indexOf('challenges.') !== -1) return;
  if (window.__bananaImgOptInstalled) return;
  window.__bananaImgOptInstalled = true;
  var MAX_W = 800;

  function trimSrcset(img) {
    if (!img.srcset || img.__bSrcsetDone) return;
    img.__bSrcsetDone = true;
    var parts = img.srcset.split(',').map(function(s) { return s.trim(); }).filter(Boolean);
    var small = parts.filter(function(p) {
      var m = p.match(/\s+(\d+)w$/);
      return !m || parseInt(m[1], 10) <= MAX_W;
    });
    if (small.length > 0 && small.length < parts.length) {
      img.srcset = small.join(', ');
    }
  }

  function trimCdnUrl(img) {
    if (!img.src || img.__bUrlDone) return;
    img.__bUrlDone = true;
    var s = img.src;
    if (s.indexOf('i.ytimg.com/') !== -1 && s.indexOf('maxresdefault') !== -1) {
      img.src = s.replace('maxresdefault', 'hqdefault');
    } else if (s.indexOf('media.discordapp.net/') !== -1 && s.indexOf('width=') !== -1) {
      img.src = s.replace(/width=(\d+)/, function(_, w) { return 'width=' + Math.min(parseInt(w, 10), 640); });
    }
  }

  function processImg(img) {
    if (!img || img.tagName !== 'IMG') return;
    if (!img.loading) img.loading = 'lazy';
    img.decoding = 'async';
    trimSrcset(img);
    trimCdnUrl(img);
  }

  function scanAll() {
    var imgs = document.getElementsByTagName('img');
    for (var i = 0; i < imgs.length; i++) processImg(imgs[i]);
  }
  scanAll();
  if (typeof MutationObserver !== 'undefined' && document.documentElement) {
    var scanTimer = 0;
    new MutationObserver(function() {
      if (scanTimer) return;
      scanTimer = setTimeout(function() {
        scanTimer = 0;
        scanAll();
      }, 650);
    }).observe(document.documentElement, { childList: true, subtree: true });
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

  function applyVideoTransform() {
    var fs = isFsNow();
    document.documentElement.classList.toggle('banana-fs-active', fs);
    var videos = document.querySelectorAll('video');
    var mode = window.__bananaAspectMode || 'fit';
    var W = window.innerWidth || 640;
    var H = window.innerHeight || 480;
    var sa = W / H;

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
    const char* glassTitle;
    const char* glassDesc;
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
    "Desativa blur, sombras e animações CSS pesadas.",
    "Botões Liquid Glass",
    "Gradiente e contorno com brilho (desligue para modo Flat).",
    "Otimizar imagens 4K (≤ 800px)",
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
    "Disables heavy CSS blur, shadows, and animations.",
    "Liquid Glass Buttons",
    "Glossy gradient & directional rim (turn off for Flat).",
    "Optimize 4K Images (≤ 800px)",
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
    {"Banana",   "Banana",  ImVec4(0.95f, 0.76f, 0.12f, 1.0f), ImVec4(0.98f, 0.56f, 0.14f, 1.0f), ImVec4(0.07f, 0.07f, 0.08f, 1.0f)},
    {"Azul",     "Blue",    ImVec4(0.24f, 0.52f, 0.96f, 1.0f), ImVec4(0.36f, 0.36f, 0.95f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Ciano",    "Cyan",    ImVec4(0.06f, 0.62f, 0.72f, 1.0f), ImVec4(0.16f, 0.48f, 0.88f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Verde",    "Green",   ImVec4(0.16f, 0.78f, 0.42f, 1.0f), ImVec4(0.08f, 0.68f, 0.60f, 1.0f), ImVec4(0.05f, 0.08f, 0.06f, 1.0f)},
    {"Roxo",     "Purple",  ImVec4(0.64f, 0.36f, 0.96f, 1.0f), ImVec4(0.88f, 0.32f, 0.68f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Rosa",     "Pink",    ImVec4(0.92f, 0.32f, 0.60f, 1.0f), ImVec4(0.68f, 0.34f, 0.95f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Laranja",  "Orange",  ImVec4(0.96f, 0.46f, 0.14f, 1.0f), ImVec4(0.95f, 0.28f, 0.36f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)},
    {"Vermelho", "Red",     ImVec4(0.92f, 0.27f, 0.30f, 1.0f), ImVec4(0.96f, 0.44f, 0.22f, 1.0f), ImVec4(1.00f, 1.00f, 1.00f, 1.0f)}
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
static bool WakeCinemaModeIfActive(AppState& app, bool down, bool prevDown);

void PollTouchDevices(std::vector<TouchDevice>& devs, AppState& app) {
    ImGuiIO& io = ImGui::GetIO();
    for (auto& td : devs) {
        struct input_event ev{};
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
                    float px = static_cast<float>(g_panelW) + nx * static_cast<float>(g_panelW);
                    float py = ny * static_cast<float>(g_panelH);
                    io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
                    io.AddMousePosEvent(px, py);
                    io.AddMouseButtonEvent(0, td.down);
                }
            }
        }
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
        } else {
            st.velY = 0.0f;
        }

        if (allowHorizontal && std::abs(st.velX) > 0.35f) {
            float nextX = std::clamp(win->Scroll.x + st.velX, 0.0f, win->ScrollMax.x);
            ImGui::SetScrollX(nextX);
            st.velX *= 0.89f;
            if (nextX <= 0.0f || nextX >= win->ScrollMax.x) st.velX = 0.0f;
            MarkUserActivity(app);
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
            int copyW = std::min(w, g_panelW);
            int copyH = std::min(h, g_panelH);
            if (g_hasBgraExt && stride == g_panelW * 4 && copyW == g_panelW) {
                std::memcpy(tab->rgbaBuf.data(), src, static_cast<size_t>(copyH) * g_panelW * 4);
            } else if (g_hasBgraExt) {
                for (int y = 0; y < copyH; ++y) {
                    std::memcpy(&tab->rgbaBuf[y * g_panelW], src + y * stride, static_cast<size_t>(copyW) * 4);
                }
            } else {
                for (int y = 0; y < copyH; ++y) {
                    const auto* row = reinterpret_cast<const uint32_t*>(src + y * stride);
                    uint32_t* dst = &tab->rgbaBuf[y * g_panelW];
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
    KbLayer kbLayer = KbLayer::Alpha;
    bool shiftOn = false;
    bool typeToPage = false;
    bool editingProfileName = false;

    // Settings (persisted)
    Lang lang = Lang::PtBr;
    ThemeMode theme = ThemeMode::ZenDark;
    int accentIdx = 0;
    bool mobileMode = true;
    bool adBlockEnabled = true;
    int defaultZoomPct = 80;
    SearchEngine searchEngine = SearchEngine::DdgLite;
    VideoAspect videoAspect = VideoAspect::Fit;
    VideoQuality videoQuality = VideoQuality::Cap480p;
    bool liteMode = false;
    bool glassButtons = true;
    bool limitImages = true;
    bool useStartPage = true;
    std::string userName;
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
    uint32_t lastBottomTouchMs = 0;
    uint32_t lastCinemaTapMs = 0;
    uint32_t clearedToastUntil = 0;
    std::string topToastText;
    uint32_t topToastUntil = 0;

    // Status bar cache (clock + battery + HW info)
    std::string clockStr = "00:00";
    BatteryStatus battery;
    uint32_t lastSysPollMs = 0;
    size_t totalRamMb = 3072;
    std::string glRendererStr = "OpenGL ES 2.0";

    std::vector<Bookmark> bookmarks;
    std::vector<Bookmark> history;
    std::vector<DownloadItem*> downloads;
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

    bool isDarkUi() const { return theme != ThemeMode::ZenLight; }

    WebTab* currentTab() { return tabs[activeTabIdx]; }

    void syncUrlBuf() {
        std::snprintf(urlBuf, sizeof(urlBuf), "%s", currentTab()->url.c_str());
    }

    void showTopToast(const std::string& msg, uint32_t durationMs = 1700) {
        topToastText = msg;
        topToastUntil = SDL_GetTicks() + durationMs;
        lastActivityMs = SDL_GetTicks();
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
        std::fprintf(stderr, "[mem] Hibernated inactive tab #%d (%s)\n", t->id, t->url.c_str());
    }

    void hibernateInactiveTabs() {
        int maxActive = (totalRamMb <= 1536) ? 1 : 2;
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
        for (int i = 0; i < toHibernate; ++i) {
            if (now - bgLive[i]->lastActiveMs >= 45000) {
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
        if (!on) lastBottomTouchMs = now;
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

    void exitFullscreenNow() {
        if (tabs.empty() || !currentTab()->webView) return;
        WebTab* t = currentTab();
        EvalJs(t->webView, "if(window.__bananaExitFs)window.__bananaExitFs();else{try{document.exitFullscreen();}catch(e){}try{document.webkitExitFullscreen();}catch(e){}}");
        isFullscreen = false;
    }

    void toggleFullscreenNow() {
        if (tabs.empty() || !currentTab()->webView) return;
        if (isFullscreen) {
            exitFullscreenNow();
            return;
        }
        isFullscreen = true;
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
        WebKitSettings* ws = webkit_web_view_get_settings(t->webView);
        webkit_settings_set_user_agent(ws, mobileMode ? kMobileUserAgent : kDesktopUserAgent);
        webkit_settings_set_enable_mediasource(ws, TRUE);
        webkit_settings_set_enable_webaudio(ws, TRUE);
        webkit_settings_set_enable_webgl(ws, TRUE);
        webkit_settings_set_enable_media(ws, TRUE);
        webkit_settings_set_enable_media_capabilities(ws, TRUE);
        webkit_settings_set_enable_media_stream(ws, TRUE);
        webkit_settings_set_enable_fullscreen(ws, TRUE);
        webkit_settings_set_media_playback_requires_user_gesture(ws, FALSE);
        webkit_settings_set_media_playback_allows_inline(ws, TRUE);
        webkit_settings_set_enable_page_cache(ws, TRUE);
        webkit_settings_set_enable_smooth_scrolling(ws, FALSE);
        webkit_settings_set_enable_write_console_messages_to_stdout(ws, hasGl ? FALSE : TRUE);
        webkit_web_view_set_zoom_level(t->webView, t->zoomPct / 100.0);
        applyVideoAspectToView(t->webView);
    }

    void applyAdBlockState() {
        if (!contentManager) return;
        webkit_user_content_manager_remove_all_filters(contentManager);
        webkit_user_content_manager_remove_all_style_sheets(contentManager);
        webkit_user_content_manager_remove_all_scripts(contentManager);

        // Always keep Fullscreen/Aspect UX helpers + Google Avatar sync (restricted by allow_list!)
        if (baseUxStyle) webkit_user_content_manager_add_style_sheet(contentManager, baseUxStyle);
        if (baseUxScript) webkit_user_content_manager_add_script(contentManager, baseUxScript);
        if (avatarScript) webkit_user_content_manager_add_script(contentManager, avatarScript);

        // Optional Lite Mode CSS (removes heavy blur/shadows/animations on Discord & heavy sites)
        if (liteMode && liteModeStyle) {
            webkit_user_content_manager_add_style_sheet(contentManager, liteModeStyle);
        }

        // Optional 4K Image Resolution Limiter (<= 800px)
        if (limitImages && imageOptScript) {
            webkit_user_content_manager_add_script(contentManager, imageOptScript);
        }

        // YouTube H.264 30fps quality cap (dramatically reduces CPU load on 640x480 screen)
        if (videoQuality == VideoQuality::Cap480p && ytQualityScript480) {
            webkit_user_content_manager_add_script(contentManager, ytQualityScript480);
        } else if (videoQuality == VideoQuality::Cap360p && ytQualityScript360) {
            webkit_user_content_manager_add_script(contentManager, ytQualityScript360);
        }

        if (adBlockEnabled) {
            if (adBlockFilter) webkit_user_content_manager_add_filter(contentManager, adBlockFilter);
            if (adBlockStyle) webkit_user_content_manager_add_style_sheet(contentManager, adBlockStyle);
            if (adBlockScript) webkit_user_content_manager_add_script(contentManager, adBlockScript);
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
            } else if (k == "glass") {
                glassButtons = (v != "0");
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
                &kFdoEglClient, t, static_cast<uint32_t>(g_panelW), static_cast<uint32_t>(g_panelH));
        } else {
            t->exportable = wpe_view_backend_exportable_fdo_create(
                &kFdoClient, t, static_cast<uint32_t>(g_panelW), static_cast<uint32_t>(g_panelH));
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

        g_signal_connect(t->webView, "notify::uri", G_CALLBACK(OnUriChanged), this);
        g_signal_connect(t->webView, "notify::title", G_CALLBACK(OnTitleChanged), this);
        g_signal_connect(t->webView, "notify::estimated-load-progress", G_CALLBACK(OnProgressChanged), this);
        g_signal_connect(t->webView, "load-changed", G_CALLBACK(OnLoadChanged), this);
        g_signal_connect(t->webView, "load-failed", G_CALLBACK(OnLoadFailed), this);
        g_signal_connect(t->webView, "web-process-terminated", G_CALLBACK(OnWebProcessTerminated), this);
        g_signal_connect(t->webView, "enter-fullscreen", G_CALLBACK(+[](WebKitWebView* view, gpointer ud) -> gboolean {
            auto* a = static_cast<AppState*>(ud);
            a->isFullscreen = true;
            // Do NOT call webkit_web_view_set_zoom_level() here: mid-transition zoom resize aborts fullscreen on YouTube!
            EvalJs(view, "if(window.__bananaSetFs)window.__bananaSetFs(true);else document.documentElement.classList.add('banana-fs-active');");
            a->applyVideoAspectToView(view);
            return FALSE;
        }), this);
        g_signal_connect(t->webView, "leave-fullscreen", G_CALLBACK(+[](WebKitWebView* view, gpointer ud) -> gboolean {
            auto* a = static_cast<AppState*>(ud);
            a->isFullscreen = false;
            EvalJs(view, "if(window.__bananaSetFs)window.__bananaSetFs(false);else document.documentElement.classList.remove('banana-fs-active');");
            return FALSE;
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
        t->rgbaBuf.assign(static_cast<size_t>(g_panelW) * g_panelH, 0xFFFFFFFFu);

        if (hasGl) {
            GLenum fmt = g_hasBgraExt ? GL_BGRA_EXT : GL_RGBA;
            glGenTextures(1, &t->texId);
            glBindTexture(GL_TEXTURE_2D, t->texId);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, fmt, g_panelW, g_panelH, 0, fmt, GL_UNSIGNED_BYTE, t->rgbaBuf.data());
            glBindTexture(GL_TEXTURE_2D, 0);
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
        if (persist) saveSession();
        return t;
    }

    void closeTab(int idx) {
        if (tabs.size() <= 1) return;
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

        if (activeTabIdx >= static_cast<int>(tabs.size())) {
            activeTabIdx = static_cast<int>(tabs.size()) - 1;
        }
        syncUrlBuf();
        updateTabActivityStates();
        saveSession();
    }

    void dispatchSmoothScroll(double dx, double dy, int ix = -1, int iy = -1) {
        if (tabs.empty()) return;
        WebTab* t = currentTab();
        if (!t->wpeBackend) return;
        if (ix < 0) ix = g_panelW / 2;
        if (iy < 0) iy = g_panelH / 2;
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

    void queueZoomChange(int newPct) {
        WebTab* t = currentTab();
        t->zoomPct = std::clamp(newPct, 60, 180);
        t->zoomDirty = true;
        t->zoomApplyAtMs = SDL_GetTicks() + 200; // 200ms debounce avoids stacked reflow freezes
        defaultZoomPct = t->zoomPct;
        saveSettings();
    }
};

static void MarkUserActivity(AppState& app) {
    app.lastActivityMs = SDL_GetTicks();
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
                } else if (app.startGoRect.contains(tx, ty)) {
                    if (app.urlBuf[0] != '\0') {
                        app.editingProfileName = false;
                        app.navigate(app.urlBuf);
                    } else {
                        app.editingProfileName = false;
                        app.typeToPage = false;
                        app.mode = DeckMode::Keyboard;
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
    int32_t ix = static_cast<int32_t>(std::clamp(x, 0.0f, static_cast<float>(g_panelW - 1)));
    int32_t iy = static_cast<int32_t>(std::clamp(y, 0.0f, static_cast<float>(g_panelH - 1)));

    if (down && !prevDown) {
        // Touching immediately halts any ongoing kinetic momentum scroll
        bool wasGliding = (std::hypot(app.scrollVelX, app.scrollVelY) > 2.5f);
        app.scrollVelX = 0.0f;
        app.scrollVelY = 0.0f;
        app.pendingScrollDx = 0.0;
        app.pendingScrollDy = 0.0;

        if (ms - app.lastTopTapUpMs < 150 && !wasGliding) {
            app.topTouchActive = false;
            return;
        }
        app.topTouchActive = true;
        app.topStartX = x;
        app.topStartY = y;
        app.topLastX = x;
        app.topLastY = y;
        app.topDragging = wasGliding; // tapping to stop a fast fling doesn't accidentally click a link
        app.typeToPage = true;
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
            // Coalesce raw 120-250Hz evdev packets into 1 smooth scroll per 60Hz VSync frame!
            app.pendingScrollDx += sx;
            app.pendingScrollDy += sy;
            app.pendingScrollX = ix;
            app.pendingScrollY = iy;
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
            // Dispatch tap at the EXACT initial aim point (topStartX/Y), not the drifted lift point!
            int32_t tapX = static_cast<int32_t>(std::clamp(app.topStartX, 0.0f, static_cast<float>(g_panelW - 1)));
            int32_t tapY = static_cast<int32_t>(std::clamp(app.topStartY, 0.0f, static_cast<float>(g_panelH - 1)));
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
    auto* item = new DownloadItem();
    item->filename = "download.bin";
    app->downloads.insert(app->downloads.begin(), item);
    if (app->downloads.size() > 25) {
        delete app->downloads.back();
        app->downloads.pop_back();
    }

    using DlPair = std::pair<AppState*, DownloadItem*>;
    auto* dlPair = new DlPair(app, item);
    auto onDecideDest = +[](WebKitDownload* dl, gchar* suggested, gpointer ud) -> gboolean {
        auto* pair = static_cast<DlPair*>(ud);
        std::string fname = (suggested && suggested[0]) ? SanitizeFilename(suggested) : "download.bin";
        fs::create_directories(pair->first->downloadDir);
        std::string fullPath = pair->first->downloadDir + "/" + fname;
        pair->second->filename = fname;
        pair->second->destination = fullPath;
        webkit_download_set_destination(dl, fullPath.c_str());
        std::fprintf(stderr, "[download] Saving to %s\n", fullPath.c_str());
        return TRUE;
    };
    g_signal_connect(download, "decide-destination", G_CALLBACK(onDecideDest), dlPair);

    g_signal_connect(download, "notify::estimated-progress",
        G_CALLBACK(+[](WebKitDownload* dl, GParamSpec*, gpointer ud) {
            static_cast<DownloadItem*>(ud)->progress = webkit_download_get_estimated_progress(dl);
        }), item);

    g_signal_connect(download, "finished",
        G_CALLBACK(+[](WebKitDownload*, gpointer ud) {
            auto* it = static_cast<DownloadItem*>(ud);
            it->progress = 1.0;
            it->finished = true;
        }), item);

    g_signal_connect(download, "failed",
        G_CALLBACK(+[](WebKitDownload*, GError* err, gpointer ud) {
            auto* it = static_cast<DownloadItem*>(ud);
            it->failed = true;
            std::fprintf(stderr, "[download] Failed: %s\n", err ? err->message : "unknown");
        }), item);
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
    if (title && title[0] != '\0') t->title = title;
}

static void OnProgressChanged(WebKitWebView* view, GParamSpec*, gpointer userData) {
    auto* app = static_cast<AppState*>(userData);
    WebTab* t = FindTabByView(app, view);
    if (!t) return;
    t->loadProgress = webkit_web_view_get_estimated_load_progress(view);
    MarkUserActivity(*app);
}

static void OnLoadFailed(WebKitWebView* view, WebKitLoadEvent, gchar* failingUri, GError* error, gpointer userData) {
    auto* app = static_cast<AppState*>(userData);
    WebTab* t = app ? FindTabByView(app, view) : nullptr;
    if (t && t->showStartPage && t->startPageLoading) {
        t->startPageLoading = false;
        t->loading = false;
        app->showTopToast((app->lang == Lang::PtBr) ? "Falha ao carregar página" : "Failed to load page", 2200);
    }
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
            std::fprintf(stderr, "[wpe] Crash-loop guard triggered (%d crashes in 20s) — stopped auto-reload.\n", t->crashCount);
            return;
        }
    }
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
    std::fprintf(stderr, "[wpe] Load event %d for %s\n", static_cast<int>(event), t->url.c_str());
}

// -------------------- ZEN THEME & CUSTOM WIDGETS --------------------
void ApplyBananaTheme(ThemeMode theme, int accentIdx) {
    accentIdx = std::clamp(accentIdx, 0, kAccentCount - 1);
    const ImVec4& accent = kAccents[accentIdx].color;

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f;
    style.ChildRounding = Sx(11.0f);
    style.FrameRounding = Sx(9.0f);
    style.GrabRounding = Sx(8.0f);
    style.ScrollbarRounding = Sx(8.0f);
    style.ScrollbarSize = Sx(7.0f);
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.FrameBorderSize = 1.0f;
    style.WindowPadding = ImVec2(Sx(9.0f), Sx(8.0f));
    style.ItemSpacing = ImVec2(Sx(6.0f), Sx(6.0f));
    style.FramePadding = ImVec2(Sx(9.0f), Sx(6.0f));

    ImVec4* c = style.Colors;
    if (theme == ThemeMode::ZenDark) {
        // Deep neutral charcoal grays inspired by Zen Browser (zero blue tint!)
        c[ImGuiCol_WindowBg]         = ImVec4(0.082f, 0.082f, 0.090f, 1.00f); // #151517
        c[ImGuiCol_ChildBg]          = ImVec4(0.114f, 0.114f, 0.125f, 1.00f); // #1d1d20
        c[ImGuiCol_FrameBg]          = ImVec4(0.063f, 0.063f, 0.071f, 1.00f); // #101012
        c[ImGuiCol_FrameBgHovered]   = ImVec4(0.135f, 0.135f, 0.148f, 1.00f);
        c[ImGuiCol_FrameBgActive]    = ImVec4(0.165f, 0.165f, 0.180f, 1.00f);
        c[ImGuiCol_Button]           = ImVec4(0.160f, 0.160f, 0.174f, 1.00f); // #29292c
        c[ImGuiCol_ButtonHovered]    = ImVec4(0.215f, 0.215f, 0.232f, 1.00f);
        c[ImGuiCol_ButtonActive]     = accent;
        c[ImGuiCol_Border]           = ImVec4(1.00f, 1.00f, 1.00f, 0.105f);   // crisp subtle Zen glass border
        c[ImGuiCol_Text]             = ImVec4(0.945f, 0.945f, 0.955f, 1.00f);
        c[ImGuiCol_TextDisabled]     = ImVec4(0.56f, 0.56f, 0.60f, 1.00f);
        c[ImGuiCol_Separator]        = ImVec4(1.00f, 1.00f, 1.00f, 0.09f);
        c[ImGuiCol_ScrollbarBg]      = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
        c[ImGuiCol_ScrollbarGrab]    = ImVec4(1.0f, 1.0f, 1.0f, 0.22f);
        c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(1.0f, 1.0f, 1.0f, 0.36f);
        c[ImGuiCol_ScrollbarGrabActive]  = accent;
        c[ImGuiCol_PlotHistogram]    = accent;
    } else if (theme == ThemeMode::PureBlack) {
        // Pure OLED black for night/cinema viewing
        c[ImGuiCol_WindowBg]         = ImVec4(0.000f, 0.000f, 0.000f, 1.00f);
        c[ImGuiCol_ChildBg]          = ImVec4(0.047f, 0.047f, 0.055f, 1.00f);
        c[ImGuiCol_FrameBg]          = ImVec4(0.025f, 0.025f, 0.032f, 1.00f);
        c[ImGuiCol_FrameBgHovered]   = ImVec4(0.085f, 0.085f, 0.095f, 1.00f);
        c[ImGuiCol_FrameBgActive]    = ImVec4(0.115f, 0.115f, 0.130f, 1.00f);
        c[ImGuiCol_Button]           = ImVec4(0.098f, 0.098f, 0.110f, 1.00f);
        c[ImGuiCol_ButtonHovered]    = ImVec4(0.155f, 0.155f, 0.172f, 1.00f);
        c[ImGuiCol_ButtonActive]     = accent;
        c[ImGuiCol_Border]           = ImVec4(1.00f, 1.00f, 1.00f, 0.125f);
        c[ImGuiCol_Text]             = ImVec4(0.95f, 0.95f, 0.96f, 1.00f);
        c[ImGuiCol_TextDisabled]     = ImVec4(0.52f, 0.52f, 0.57f, 1.00f);
        c[ImGuiCol_Separator]        = ImVec4(1.00f, 1.00f, 1.00f, 0.10f);
        c[ImGuiCol_ScrollbarBg]      = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
        c[ImGuiCol_ScrollbarGrab]    = ImVec4(1.0f, 1.0f, 1.0f, 0.22f);
        c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(1.0f, 1.0f, 1.0f, 0.36f);
        c[ImGuiCol_ScrollbarGrabActive]  = accent;
        c[ImGuiCol_PlotHistogram]    = accent;
    } else {
        // Zen Light
        c[ImGuiCol_WindowBg]         = ImVec4(0.945f, 0.945f, 0.958f, 1.00f);
        c[ImGuiCol_ChildBg]          = ImVec4(0.905f, 0.905f, 0.922f, 1.00f);
        c[ImGuiCol_FrameBg]          = ImVec4(1.000f, 1.000f, 1.000f, 1.00f);
        c[ImGuiCol_FrameBgHovered]   = ImVec4(0.965f, 0.965f, 0.978f, 1.00f);
        c[ImGuiCol_FrameBgActive]    = ImVec4(0.940f, 0.940f, 0.960f, 1.00f);
        c[ImGuiCol_Button]           = ImVec4(1.000f, 1.000f, 1.000f, 1.00f);
        c[ImGuiCol_ButtonHovered]    = ImVec4(0.930f, 0.932f, 0.950f, 1.00f);
        c[ImGuiCol_ButtonActive]     = accent;
        c[ImGuiCol_Border]           = ImVec4(0.00f, 0.00f, 0.00f, 0.12f);
        c[ImGuiCol_Text]             = ImVec4(0.09f, 0.09f, 0.11f, 1.00f);
        c[ImGuiCol_TextDisabled]     = ImVec4(0.42f, 0.42f, 0.47f, 1.00f);
        c[ImGuiCol_Separator]        = ImVec4(0.00f, 0.00f, 0.00f, 0.09f);
        c[ImGuiCol_ScrollbarBg]      = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
        c[ImGuiCol_ScrollbarGrab]    = ImVec4(0.0f, 0.0f, 0.0f, 0.22f);
        c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.0f, 0.0f, 0.0f, 0.36f);
        c[ImGuiCol_ScrollbarGrabActive]  = accent;
        c[ImGuiCol_PlotHistogram]    = accent;
    }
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
        : (isDark ? IM_COL32(62, 62, 70, 255) : IM_COL32(195, 195, 206, 255));
    ImU32 borderCol = *v
        ? ImGui::ColorConvertFloat4ToU32(ImVec4(accent.x, accent.y, accent.z, 0.9f))
        : (isDark ? IM_COL32(255, 255, 255, 34) : IM_COL32(0, 0, 0, 32));
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), bgCol, radius);
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), borderCol, radius, 0, 1.0f);

    float pad = Sx(3.0f);
    float thumbR = radius - pad;
    float cx = *v ? (p.x + w - radius) : (p.x + radius);
    dl->AddCircleFilled(ImVec2(cx, p.y + radius), thumbR, IM_COL32(255, 255, 255, 255), 18);
    return clicked;
}

enum class BtnStyle { Secondary, Primary, Danger, Success, SpecialKey };

static ImVec4 MixColor(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}

static void DrawLiquidGlassRect(ImDrawList* dl, ImVec2 pMin, ImVec2 pMax, float rounding,
                                const ImVec4& baseCol, bool dark, bool colored, bool isGlass,
                                const ImVec4* customRim = nullptr) {
    float w = pMax.x - pMin.x;
    float h = pMax.y - pMin.y;
    if (w <= 1.0f || h <= 1.0f) return;
    float r = std::min(rounding, std::min(w, h) * 0.5f);

    if (!isGlass) {
        ImVec4 bd = customRim ? *customRim : (colored ? baseCol : ImGui::GetStyleColorVec4(ImGuiCol_Border));
        dl->AddRectFilled(pMin, pMax, ImGui::ColorConvertFloat4ToU32(baseCol), r);
        dl->AddRect(pMin, pMax, ImGui::ColorConvertFloat4ToU32(bd), r, 0, customRim ? Sx(1.6f) : 1.0f);
        return;
    }

    // Sphere-inspired Liquid Glass:
    // 1. Centered triangle fan with silky BL<->TR diagonal specular sheen & deep shaded TL/BR corners
    ImVec4 sheenCol, cornerCol, innerShadCol, rimBright, rimSoft;
    if (colored) {
        sheenCol     = MixColor(baseCol, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.28f);
        cornerCol    = MixColor(baseCol, ImVec4(0.0f, 0.0f, 0.0f, 1.0f), 0.28f);
        innerShadCol = ImVec4(0.0f, 0.0f, 0.0f, 0.26f);
        rimBright    = customRim ? *customRim : MixColor(baseCol, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.65f);
        rimSoft      = customRim ? *customRim : MixColor(baseCol, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), 0.20f);
    } else if (dark) {
        sheenCol     = MixColor(baseCol, ImVec4(0.56f, 0.57f, 0.62f, 1.0f), 0.52f);
        cornerCol    = MixColor(baseCol, ImVec4(0.02f, 0.02f, 0.03f, 1.0f), 0.66f);
        innerShadCol = ImVec4(0.0f, 0.0f, 0.0f, 0.42f);
        rimBright    = customRim ? *customRim : ImVec4(0.86f, 0.87f, 0.92f, 0.72f);
        rimSoft      = customRim ? *customRim : ImVec4(0.32f, 0.33f, 0.38f, 0.36f);
    } else {
        sheenCol     = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
        cornerCol    = MixColor(baseCol, ImVec4(0.75f, 0.77f, 0.82f, 1.0f), 0.54f);
        innerShadCol = ImVec4(0.42f, 0.44f, 0.50f, 0.26f);
        rimBright    = customRim ? *customRim : ImVec4(1.00f, 1.00f, 1.00f, 0.96f);
        rimSoft      = customRim ? *customRim : ImVec4(0.64f, 0.66f, 0.72f, 0.54f);
    }

    dl->PathClear();
    dl->PathRect(pMin, pMax, r, ImDrawFlags_RoundCornersAll);
    const int n = dl->_Path.Size;
    if (n >= 3) {
        const ImVec2 uv = dl->_Data->TexUvWhitePixel;
        ImVec2 center((pMin.x + pMax.x) * 0.5f, (pMin.y + pMax.y) * 0.5f);
        dl->PrimReserve(n * 3, n + 1);
        ImDrawIdx centerIdx = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
        dl->PrimWriteVtx(center, uv, ImGui::ColorConvertFloat4ToU32(sheenCol));
        for (int i = 0; i < n; ++i) {
            const ImVec2& pt = dl->_Path[i];
            float nx = (pt.x - pMin.x) / w;
            float ny = (pt.y - pMin.y) / h;
            float d = std::clamp(std::fabs((nx + ny) - 1.0f), 0.0f, 1.0f);
            float t = d * d * (3.0f - 2.0f * d);
            ImVec4 vcol = MixColor(sheenCol, cornerCol, t);
            dl->PrimWriteVtx(pt, uv, ImGui::ColorConvertFloat4ToU32(vcol));
        }
        for (int i = 0; i < n; ++i) {
            ImDrawIdx i0 = static_cast<ImDrawIdx>(centerIdx + 1 + i);
            ImDrawIdx i1 = static_cast<ImDrawIdx>(centerIdx + 1 + ((i + 1) % n));
            dl->PrimWriteIdx(centerIdx);
            dl->PrimWriteIdx(i0);
            dl->PrimWriteIdx(i1);
        }
    }
    dl->PathClear();

    // 2. Soft concentric inner shadow rings for recessed glass orb volume
    for (int k = 0; k < 3; ++k) {
        float inset = Sx(1.3f + k * 1.55f);
        if (inset * 2.0f >= std::min(w, h) - 2.0f) break;
        float alphaMul = (k == 0) ? 1.0f : ((k == 1) ? 0.52f : 0.22f);
        ImVec4 sc = innerShadCol;
        sc.w *= alphaMul;
        dl->AddRect(
            ImVec2(pMin.x + inset, pMin.y + inset),
            ImVec2(pMax.x - inset, pMax.y - inset),
            ImGui::ColorConvertFloat4ToU32(sc),
            std::max(1.0f, r - inset * 0.7f), 0, Sx(1.8f)
        );
    }

    // 3. Crisp bright outer specular glass rim
    int rimStart = dl->VtxBuffer.Size;
    dl->AddRect(pMin, pMax, IM_COL32(255, 255, 255, 255), r, 0, customRim ? Sx(1.85f) : Sx(1.60f));
    if (customRim) {
        ImU32 rc = ImGui::ColorConvertFloat4ToU32(*customRim);
        for (int i = rimStart; i < dl->VtxBuffer.Size; ++i) dl->VtxBuffer[i].col = rc;
    } else {
        for (int i = rimStart; i < dl->VtxBuffer.Size; ++i) {
            const ImVec2& pt = dl->VtxBuffer[i].pos;
            float nx = (pt.x - pMin.x) / w;
            float ny = (pt.y - pMin.y) / h;
            float d = std::clamp(std::fabs((nx + ny) - 1.0f), 0.0f, 1.0f);
            float t = std::clamp(d * 0.85f, 0.0f, 1.0f);
            ImVec4 rc = MixColor(rimBright, rimSoft, t);
            dl->VtxBuffer[i].col = ImGui::ColorConvertFloat4ToU32(rc);
        }
    }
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
    const bool dark = app.isDarkUi();

    if (allowRepeat) ImGui::PushButtonRepeat(true);
    bool clicked = ImGui::InvisibleButton(label, size);
    bool held = ImGui::IsItemActive();
    bool hovered = ImGui::IsItemHovered();
    if (allowRepeat) ImGui::PopButtonRepeat();

    ImVec2 pMax(p.x + size.x, p.y + size.y);
    float rounding = ImGui::GetStyle().FrameRounding;

    ImVec4 baseCol;
    ImVec4 txtCol = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    bool colored = false;
    if (bstyle == BtnStyle::Primary) {
        baseCol = acc.color;
        txtCol = acc.textOnAccent;
        colored = true;
    } else if (bstyle == BtnStyle::Danger) {
        baseCol = ImVec4(0.76f, 0.18f, 0.21f, 1.0f);
        txtCol = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
        colored = true;
    } else if (bstyle == BtnStyle::Success) {
        baseCol = ImVec4(0.14f, 0.56f, 0.35f, 1.0f);
        txtCol = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
        colored = true;
    } else if (bstyle == BtnStyle::SpecialKey) {
        baseCol = (app.theme == ThemeMode::PureBlack)
                      ? ImVec4(0.080f, 0.080f, 0.092f, 1.0f)
                      : (dark ? ImVec4(0.135f, 0.135f, 0.150f, 1.0f)
                              : ImVec4(0.865f, 0.870f, 0.895f, 1.0f));
    } else {
        baseCol = ImGui::GetStyleColorVec4(ImGuiCol_Button);
    }

    if (held) {
        baseCol = MixColor(baseCol, ImVec4(0.0f, 0.0f, 0.0f, 1.0f), 0.18f);
    } else if (hovered) {
        baseCol = MixColor(baseCol, ImVec4(1.0f, 1.0f, 1.0f, 1.0f), dark ? 0.07f : 0.04f);
    }

    DrawLiquidGlassRect(dl, p, pMax, rounding, baseCol, dark, colored, app.glassButtons);

    const char* textEnd = ImGui::FindRenderedTextEnd(label);
    if (textEnd > label) {
        ImVec2 ts = ImGui::CalcTextSize(label, textEnd);
        ImVec2 tp(p.x + (size.x - ts.x) * 0.5f, p.y + (size.y - ts.y) * 0.5f);
        dl->AddText(tp, ImGui::ColorConvertFloat4ToU32(txtCol), label, textEnd);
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
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, g_panelW, g_panelH, fmt, GL_UNSIGNED_BYTE, tab->rgbaBuf.data());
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

void DrawKeyboard(AppState& app) {
    const auto& str = S(app.lang);
    const auto& acc = kAccents[app.accentIdx];
    const bool dark = app.isDarkUi();

    // Slim utility strip right above keyboard: Profile Name Edit mode OR Target | Cinema | Fullscreen | Zoom
    if (app.editingProfileName) {
        float h = Sx(30.0f);
        float saveW = Sx(88.0f);
        float cancelW = Sx(36.0f);
        float previewW = std::max(Sx(160.0f), ImGui::GetContentRegionAvail().x - saveW - cancelW - Sx(12.0f));
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImU32 bg = dark ? IM_COL32(28, 28, 34, 255) : IM_COL32(255, 255, 255, 255);
        dl->AddRectFilled(p, ImVec2(p.x + previewW, p.y + h), bg, Sx(8.0f));
        dl->AddRect(p, ImVec2(p.x + previewW, p.y + h), ImGui::ColorConvertFloat4ToU32(acc.color), Sx(8.0f), 0, 1.5f);
        std::string badge = std::string(str.editingNameBadge) + ": " + (app.userName.empty() ? "..." : app.userName);
        ImVec2 ts = ImGui::CalcTextSize(badge.c_str());
        dl->PushClipRect(ImVec2(p.x + Sx(6.0f), p.y), ImVec2(p.x + previewW - Sx(6.0f), p.y + h), true);
        dl->AddText(ImVec2(p.x + Sx(10.0f), p.y + (h - ts.y) * 0.5f), ImGui::GetColorU32(ImGuiCol_Text), badge.c_str());
        dl->PopClipRect();
        ImGui::Dummy(ImVec2(previewW, h));

        ImGui::SameLine(0.0f, Sx(6.0f));
        if (DrawGlassButton(app, "✕##cancel_name", ImVec2(cancelW, h), BtnStyle::Secondary)) {
            app.editingProfileName = false;
            app.mode = DeckMode::Settings;
            app.settingsSec = SettingsSection::General;
        }
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (DrawGlassButton(app, str.saveNameBtn, ImVec2(saveW, h), BtnStyle::Primary)) {
            app.saveSettings();
            app.editingProfileName = false;
            app.mode = DeckMode::Settings;
            app.settingsSec = SettingsSection::General;
        }
    } else {
        float h = Sx(30.0f);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImU32 iconCol = ImGui::GetColorU32(ImGuiCol_Text);

        // Screen Off button with crisp vector crescent moon icon
        {
            ImVec2 btnPos = ImGui::GetCursorScreenPos();
            float offW = Sx(128.0f);
            if (DrawGlassButton(app, "##screen_off", ImVec2(offW, h), BtnStyle::Secondary)) {
                app.setCinemaMode(true);
            }
            ImVec2 ts = ImGui::CalcTextSize(str.cinemaLbl);
            float iconR = Sx(6.8f);
            float totalContent = iconR * 2.0f + Sx(7.0f) + ts.x;
            float startX = btnPos.x + (offW - totalContent) * 0.5f;
            DrawMoonIcon(dl, ImVec2(startX + iconR, btnPos.y + h * 0.5f), iconR, iconCol);
            dl->AddText(ImVec2(startX + iconR * 2.0f + Sx(7.0f), btnPos.y + (h - ts.y) * 0.5f), iconCol, str.cinemaLbl);
        }

        // Dedicated Fullscreen / Exit Fullscreen button with crisp vector 4-corner brackets icon!
        ImGui::SameLine(0.0f, Sx(6.0f));
        {
            ImVec2 btnPos = ImGui::GetCursorScreenPos();
            const char* fsLbl = app.isFullscreen ? str.exitFsBtn : str.enterFsBtn;
            float fsW = Sx(122.0f);
            if (DrawGlassButton(app, "##toggle_fs", ImVec2(fsW, h),
                                app.isFullscreen ? BtnStyle::Danger : BtnStyle::Secondary)) {
                app.toggleFullscreenNow();
            }
            ImU32 fsCol = app.isFullscreen ? IM_COL32(255, 255, 255, 255) : iconCol;
            ImVec2 ts = ImGui::CalcTextSize(fsLbl);
            float iconH = Sx(5.8f);
            float totalContent = iconH * 2.0f + Sx(7.0f) + ts.x;
            float startX = btnPos.x + (fsW - totalContent) * 0.5f;
            DrawFullscreenIcon(dl, ImVec2(startX + iconH, btnPos.y + h * 0.5f), iconH, fsCol, app.isFullscreen);
            dl->AddText(ImVec2(startX + iconH * 2.0f + Sx(7.0f), btnPos.y + (h - ts.y) * 0.5f), fsCol, fsLbl);
        }

        // Zoom - / 80% / + aligned flush right above keyboard
        WebTab* tab = app.currentTab();
        float zoomGroupW = Sx(146.0f);
        float rightX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - zoomGroupW;
        ImGui::SameLine(rightX);
        if (DrawGlassButton(app, "−##zoom_out", ImVec2(Sx(38.0f), h), BtnStyle::Secondary)) {
            app.queueZoomChange(tab->zoomPct - 10);
        }
        ImGui::SameLine(0.0f, Sx(4.0f));
        char zbuf[16];
        std::snprintf(zbuf, sizeof(zbuf), "%d%%", tab->zoomPct);
        if (DrawGlassButton(app, zbuf, ImVec2(Sx(62.0f), h), BtnStyle::Secondary)) {
            app.queueZoomChange(80);
        }
        ImGui::SameLine(0.0f, Sx(4.0f));
        if (DrawGlassButton(app, "+##zoom_in", ImVec2(Sx(38.0f), h), BtnStyle::Secondary)) {
            app.queueZoomChange(tab->zoomPct + 10);
        }
    }

    ImGui::Dummy(ImVec2(0.0f, Sx(4.0f)));

    static const char* kAlpha[4][10] = {
        {"q","w","e","r","t","y","u","i","o","p"},
        {"a","s","d","f","g","h","j","k","l","BKSP"},
        {"SHFT","z","x","c","v","b","n","m",".","/"},
        {"123","https://","SPACE",".com","ENTER", nullptr, nullptr, nullptr, nullptr, nullptr}
    };
    static const char* kSym[4][10] = {
        {"1","2","3","4","5","6","7","8","9","0"},
        {"@","#","$","%","&","-","_","=","+","BKSP"},
        {"!","?",":",";","(",")","[","]",".","/"},
        {"áç","www.","SPACE",".org","ENTER", nullptr, nullptr, nullptr, nullptr, nullptr}
    };
    static const char* kAcc[4][10] = {
        {"á","à","â","ã","é","ê","í","ó","ô","õ"},
        {"ú","ç","Á","É","Í","Ó","Ú","Ç",",","BKSP"},
        {"~","^","'","\"","<",">","\\","|",".","/"},
        {"ABC","https://","SPACE",".br","ENTER", nullptr, nullptr, nullptr, nullptr, nullptr}
    };

    const float availW = ImGui::GetContentRegionAvail().x;
    const float rowH = std::min(Sx(58.0f), (ImGui::GetContentRegionAvail().y - Sx(18.0f)) / 4.0f);

    if (app.fontKeys) ImGui::PushFont(app.fontKeys);

    for (int r = 0; r < 4; ++r) {
        int count = (r < 3) ? 10 : 5;
        float spacing = Sx(5.0f);
        float totalW = availW - spacing * (count - 1);

        for (int c = 0; c < count; ++c) {
            if (c > 0) ImGui::SameLine(0.0f, spacing);
            const char* key = nullptr;
            if (app.kbLayer == KbLayer::Alpha) key = kAlpha[r][c];
            else if (app.kbLayer == KbLayer::Sym) key = kSym[r][c];
            else key = kAcc[r][c];
            if (!key) continue;

            float w = totalW / count;
            if (r == 3) {
                if (std::strcmp(key, "SPACE") == 0) w = totalW * 0.34f;
                else if (std::strcmp(key, "ENTER") == 0) w = totalW * 0.19f;
                else if (std::strcmp(key, "https://") == 0 || std::strcmp(key, "www.") == 0) w = totalW * 0.17f;
                else w = totalW * 0.15f;
            }

            std::string label = key;
            bool isSpecial = false;
            bool isAccent = false;
            bool allowRepeat = true;

            if (std::strcmp(key, "BKSP") == 0) { label = "⌫"; isSpecial = true; }
            else if (std::strcmp(key, "SHFT") == 0) { label = "⇧"; isSpecial = true; allowRepeat = false; if (app.shiftOn) isAccent = true; }
            else if (std::strcmp(key, "SPACE") == 0) { label = str.spaceKey; isSpecial = true; }
            else if (std::strcmp(key, "ENTER") == 0) {
                label = app.editingProfileName ? str.saveNameBtn : (app.typeToPage ? str.sendBtn : str.goBtn);
                isAccent = true; allowRepeat = false;
            }
            else if (std::strcmp(key, "123") == 0 || std::strcmp(key, "áç") == 0 || std::strcmp(key, "ABC") == 0) {
                isSpecial = true; allowRepeat = false;
            } else if (std::strcmp(key, "https://") == 0 || std::strcmp(key, "www.") == 0 ||
                       std::strcmp(key, ".com") == 0 || std::strcmp(key, ".org") == 0 || std::strcmp(key, ".br") == 0) {
                isSpecial = true; allowRepeat = false;
            } else if (app.kbLayer == KbLayer::Alpha && app.shiftOn && label.size() == 1 &&
                       label[0] >= 'a' && label[0] <= 'z') {
                label[0] = static_cast<char>(label[0] - 'a' + 'A');
            }

            bool useSmallFont = (label.size() > 2 && std::strcmp(key, "BKSP") != 0 && std::strcmp(key, "SHFT") != 0);
            if (useSmallFont && app.fontRegular) ImGui::PushFont(app.fontRegular);

            BtnStyle keyStyle = isAccent ? BtnStyle::Primary : (isSpecial ? BtnStyle::SpecialKey : BtnStyle::Secondary);

            ImGui::PushID(r * 16 + c);
            if (DrawGlassButton(app, label.c_str(), ImVec2(w, rowH), keyStyle, allowRepeat)) {
                if (std::strcmp(key, "SHFT") == 0) {
                    app.shiftOn = !app.shiftOn;
                } else if (std::strcmp(key, "123") == 0) {
                    app.kbLayer = KbLayer::Sym;
                } else if (std::strcmp(key, "áç") == 0) {
                    app.kbLayer = KbLayer::Accents;
                } else if (std::strcmp(key, "ABC") == 0) {
                    app.kbLayer = KbLayer::Alpha;
                } else if (app.editingProfileName) {
                    if (std::strcmp(key, "BKSP") == 0) {
                        PopLastUtf8Char(app.userName);
                    } else if (std::strcmp(key, "SPACE") == 0) {
                        if (app.userName.size() < 24) app.userName += ' ';
                    } else if (std::strcmp(key, "ENTER") == 0) {
                        app.saveSettings();
                        app.editingProfileName = false;
                        app.mode = DeckMode::Settings;
                        app.settingsSec = SettingsSection::General;
                    } else if (app.userName.size() + label.size() <= 24) {
                        app.userName += label;
                        if (app.shiftOn && label.size() == 1) app.shiftOn = false;
                    }
                } else if (app.typeToPage) {
                    if (std::strcmp(key, "BKSP") == 0) app.dispatchKeySym(0xff08, 0);
                    else if (std::strcmp(key, "SPACE") == 0) app.dispatchKeySym(0x0020, ' ');
                    else if (std::strcmp(key, "ENTER") == 0) app.dispatchKeySym(0xff0d, '\r');
                    else {
                        app.sendUtf8ToPage(label);
                        if (app.shiftOn && label.size() == 1) app.shiftOn = false;
                    }
                } else {
                    std::string cur = app.urlBuf;
                    if (std::strcmp(key, "BKSP") == 0) {
                        PopLastUtf8Char(cur);
                        std::snprintf(app.urlBuf, sizeof(app.urlBuf), "%s", cur.c_str());
                    } else if (std::strcmp(key, "SPACE") == 0) {
                        cur += ' ';
                        std::snprintf(app.urlBuf, sizeof(app.urlBuf), "%s", cur.c_str());
                    } else if (std::strcmp(key, "ENTER") == 0) {
                        app.navigate(app.urlBuf);
                    } else {
                        cur += label;
                        std::snprintf(app.urlBuf, sizeof(app.urlBuf), "%s", cur.c_str());
                        if (app.shiftOn && label.size() == 1) app.shiftOn = false;
                    }
                }
            }
            ImGui::PopID();

            if (useSmallFont && app.fontRegular) ImGui::PopFont();
        }
    }

    if (app.fontKeys) ImGui::PopFont();
}

void DrawLibrary(AppState& app) {
    const auto& str = S(app.lang);
    const auto& acc = kAccents[app.accentIdx];

    float subW = (ImGui::GetContentRegionAvail().x - Sx(12.0f)) / 3.0f;
    auto subBtn = [&](const char* lbl, LibrarySubTab st) {
        bool active = (app.libSub == st);
        if (DrawGlassButton(app, lbl, ImVec2(subW, Sx(30.0f)), active ? BtnStyle::Primary : BtnStyle::Secondary)) {
            app.libSub = st;
        }
    };
    subBtn(str.subBookmarks, LibrarySubTab::Bookmarks);
    ImGui::SameLine(0.0f, Sx(6.0f));
    subBtn(str.subHistory, LibrarySubTab::History);
    ImGui::SameLine(0.0f, Sx(6.0f));
    subBtn(str.subDownloads, LibrarySubTab::Downloads);

    ImGui::Dummy(ImVec2(0.0f, Sx(4.0f)));
    ImGui::BeginChild("LibContent", ImVec2(0, 0), false);
    HandleTouchDragScroll(app, true, false);

    if (app.libSub == LibrarySubTab::Bookmarks) {
        if (app.bookmarks.empty()) {
            ImGui::TextDisabled("%s", str.noBookmarks);
        } else {
            float availW = ImGui::GetContentRegionAvail().x;
            float colW = (availW - Sx(10.0f)) * 0.5f;
            float cardH = Sx(60.0f);
            int removeIdx = -1;
            for (size_t i = 0; i < app.bookmarks.size(); ++i) {
                if (i % 2 == 1) ImGui::SameLine(0.0f, Sx(10.0f));
                ImGui::PushID(static_cast<int>(i));
                ImVec2 startPos = ImGui::GetCursorScreenPos();
                float mainBtnW = colW - Sx(32.0f);
                if (ImGui::Button("##bm_card", ImVec2(mainBtnW, cardH))) {
                    app.navigate(app.bookmarks[i].url);
                    app.mode = DeckMode::Keyboard;
                    app.typeToPage = true;
                }
                ImDrawList* dl = ImGui::GetWindowDrawList();
                DrawFaviconAt(app, dl, app.bookmarks[i].url,
                              ImVec2(startPos.x + Sx(10.0f), startPos.y + (cardH - Sx(24.0f)) * 0.5f), Sx(24.0f));
                ImU32 textCol = ImGui::GetColorU32(ImGuiCol_Text);
                ImU32 dimCol  = ImGui::GetColorU32(ImGuiCol_TextDisabled);
                dl->AddText(ImVec2(startPos.x + Sx(42.0f), startPos.y + Sx(10.0f)), textCol,
                            TruncateUtf8(app.bookmarks[i].title, 20).c_str());
                dl->AddText(ImVec2(startPos.x + Sx(42.0f), startPos.y + Sx(32.0f)), dimCol,
                            TruncateUtf8(ExtractDomain(app.bookmarks[i].url), 24).c_str());
                ImGui::SameLine(0.0f, Sx(2.0f));
                if (ImGui::Button("✕##del_bm", ImVec2(Sx(30.0f), cardH))) {
                    removeIdx = static_cast<int>(i);
                }
                ImGui::PopID();
            }
            if (removeIdx >= 0) {
                app.bookmarks.erase(app.bookmarks.begin() + removeIdx);
                app.saveBookmarks();
            }
        }
    } else if (app.libSub == LibrarySubTab::History) {
        if (app.history.empty()) {
            ImGui::TextDisabled("%s", str.noHistory);
        } else {
            float fullW = ImGui::GetContentRegionAvail().x;
            float rowH = Sx(48.0f);
            for (size_t i = 0; i < app.history.size(); ++i) {
                ImGui::PushID(2000 + static_cast<int>(i));
                ImVec2 pos = ImGui::GetCursorScreenPos();
                if (ImGui::Button("##hist_row", ImVec2(fullW, rowH))) {
                    app.navigate(app.history[i].url);
                    app.mode = DeckMode::Keyboard;
                    app.typeToPage = true;
                }
                ImDrawList* dl = ImGui::GetWindowDrawList();
                DrawFaviconAt(app, dl, app.history[i].url,
                              ImVec2(pos.x + Sx(10.0f), pos.y + (rowH - Sx(22.0f)) * 0.5f), Sx(22.0f));
                dl->AddText(ImVec2(pos.x + Sx(40.0f), pos.y + Sx(6.0f)), ImGui::GetColorU32(ImGuiCol_Text),
                            TruncateUtf8(app.history[i].title, 48).c_str());
                dl->AddText(ImVec2(pos.x + Sx(40.0f), pos.y + Sx(25.0f)), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                            TruncateUtf8(app.history[i].url, 56).c_str());
                ImGui::PopID();
            }
        }
    } else {
        if (app.downloads.empty()) {
            ImGui::TextDisabled("%s", str.noDownloads);
        } else {
            for (const DownloadItem* d : app.downloads) {
                char line[160];
                const char* st = d->failed ? "ERRO" : (d->finished ? "OK" : "...");
                std::snprintf(line, sizeof(line), "%s  (%d%%) [%s]",
                              d->filename.c_str(), static_cast<int>(d->progress * 100.0), st);
                ImGui::TextUnformatted(line);
                ImGui::ProgressBar(static_cast<float>(d->progress), ImVec2(-1.0f, Sx(10.0f)), "");
                ImGui::Spacing();
            }
        }
    }

    ImGui::EndChild();
}

void DrawSettings(AppState& app) {
    const auto& str = S(app.lang);
    const auto& acc = kAccents[app.accentIdx];
    const bool dark = app.isDarkUi();

    // Zen Browser-style 2-pane Settings: Left category sidebar + Right scrollable content pane
    const float sidebarW = Sx(146.0f);
    ImVec4 sideBg = (app.theme == ThemeMode::PureBlack)
                        ? ImVec4(0.03f, 0.03f, 0.035f, 1.0f)
                        : (dark ? ImVec4(0.095f, 0.095f, 0.105f, 1.0f)
                                : ImVec4(0.885f, 0.888f, 0.905f, 1.0f));
    ImVec4 cardBg = (app.theme == ThemeMode::PureBlack)
                        ? ImVec4(0.075f, 0.075f, 0.088f, 1.0f)
                        : (dark ? ImVec4(0.145f, 0.145f, 0.158f, 1.0f)
                                : ImVec4(0.975f, 0.975f, 0.985f, 1.0f));

    ImGui::PushStyleColor(ImGuiCol_ChildBg, sideBg);
    ImGui::BeginChild("SettingsSidebar", ImVec2(sidebarW, 0), true);
    HandleTouchDragScroll(app, true, false);

    auto sideItem = [&](const char* icon, const char* label, SettingsSection sec) {
        bool active = (app.settingsSec == sec);
        float itemH = Sx(38.0f);
        float itemW = ImGui::GetContentRegionAvail().x;
        ImVec2 pos = ImGui::GetCursorScreenPos();

        if (active) {
            ImVec4 pillBg = dark ? ImVec4(0.22f, 0.22f, 0.245f, 1.0f) : ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, pillBg);
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(acc.color.x, acc.color.y, acc.color.z, 0.75f));
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
        }

        char idBuf[64];
        std::snprintf(idBuf, sizeof(idBuf), "##sec_%d", static_cast<int>(sec));
        if (ImGui::Button(idBuf, ImVec2(itemW, itemH))) {
            app.settingsSec = sec;
        }
        ImGui::PopStyleColor(2);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (active) {
            // Subtle accent left pill bar (Zen style)
            dl->AddRectFilled(
                ImVec2(pos.x + Sx(3.0f), pos.y + Sx(8.0f)),
                ImVec2(pos.x + Sx(6.0f), pos.y + itemH - Sx(8.0f)),
                ImGui::ColorConvertFloat4ToU32(acc.color), Sx(2.0f)
            );
        }
        ImU32 txtCol = active ? ImGui::GetColorU32(ImGuiCol_Text)
                              : ImGui::GetColorU32(ImGuiCol_TextDisabled);
        char full[64];
        std::snprintf(full, sizeof(full), "%s  %s", icon, label);
        ImVec2 ts = ImGui::CalcTextSize(full);
        dl->AddText(ImVec2(pos.x + Sx(12.0f), pos.y + (itemH - ts.y) * 0.5f), txtCol, full);
    };

    sideItem("⚙", str.secGeneral, SettingsSection::General);
    sideItem("◈", str.secAppearance, SettingsSection::Appearance);
    sideItem("◎", str.secBrowsing, SettingsSection::Browsing);
    sideItem("◆", str.secPrivacy, SettingsSection::Privacy);
    sideItem("▣", str.secControls, SettingsSection::Controls);
    sideItem("i", str.secAbout, SettingsSection::About);

    ImGui::EndChild();
    ImGui::PopStyleColor();

    ImGui::SameLine(0.0f, Sx(8.0f));

    // Right Content Pane
    ImGui::BeginChild("SettingsRight", ImVec2(0, 0), false);
    HandleTouchDragScroll(app, true, false);

    float availW = ImGui::GetContentRegionAvail().x;
    float btnH = Sx(34.0f);

    auto sectionHeading = [&](const char* title) {
        if (app.fontBold) ImGui::PushFont(app.fontBold);
        ImGui::TextUnformatted(title);
        if (app.fontBold) ImGui::PopFont();
        ImGui::Spacing();
    };

    auto optBtn = [&](const char* label, bool selected, float w) -> bool {
        return DrawGlassButton(app, label, ImVec2(w, btnH), selected ? BtnStyle::Primary : BtnStyle::Secondary);
    };

    auto toggleCard = [&](const char* childId, const char* swId, const char* title, const char* desc, bool* val) -> bool {
        bool changed = false;
        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild(childId, ImVec2(availW, Sx(82.0f)), true, ImGuiWindowFlags_NoScrollbar);
        float innerW = ImGui::GetContentRegionAvail().x;
        float startY = ImGui::GetCursorPosY();
        float wrapEnd = ImGui::GetCursorPosX() + std::max(Sx(120.0f), innerW - Sx(58.0f));
        ImGui::PushTextWrapPos(wrapEnd);
        ImGui::TextUnformatted(title);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", desc);
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();

        ImGui::SetCursorPos(ImVec2(ImGui::GetStyle().WindowPadding.x + innerW - Sx(46.0f), startY + Sx(18.0f)));
        changed = DrawZenToggle(swId, val, acc.color, dark);
        ImGui::EndChild();
        ImGui::PopStyleColor();
        return changed;
    };

    if (app.settingsSec == SettingsSection::General) {
        sectionHeading(str.secGeneral);

        // Card: Zen-style User Profile (Avatar + Nickname + Edit button)
        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild("CardProfile", ImVec2(availW, Sx(82.0f)), true, ImGuiWindowFlags_NoScrollbar);
        {
            ImVec2 cardPos = ImGui::GetCursorScreenPos();
            float cardInnerH = ImGui::GetContentRegionAvail().y;
            float avR = Sx(24.0f);
            ImVec2 avCenter(cardPos.x + avR + Sx(4.0f), cardPos.y + cardInnerH * 0.5f);
            DrawAvatarCircle(app, ImGui::GetWindowDrawList(), avCenter, avR);

            float editW = Sx(112.0f);
            float editH = Sx(34.0f);
            float txtX = cardPos.x + avR * 2.0f + Sx(16.0f);
            float txtMaxX = cardPos.x + ImGui::GetContentRegionAvail().x - editW - Sx(8.0f);

            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->PushClipRect(ImVec2(txtX, cardPos.y), ImVec2(txtMaxX, cardPos.y + cardInnerH), true);
            ImFont* fB = app.fontBold ? app.fontBold : ImGui::GetFont();
            ImFont* fR = app.fontRegular ? app.fontRegular : ImGui::GetFont();
            std::string dispName = app.userName.empty() ? std::string(str.profileNoName) : app.userName;
            ImU32 nameCol = app.userName.empty() ? ImGui::GetColorU32(ImGuiCol_TextDisabled)
                                                 : ImGui::GetColorU32(ImGuiCol_Text);
            dl->AddText(fB, Sx(17.0f), ImVec2(txtX, cardPos.y + Sx(10.0f)), nameCol, dispName.c_str());

            const char* subHint = (app.avatarSource == "local")
                                      ? str.avatarLocal
                                      : ((app.avatarSource == "google") ? str.avatarGoogle : str.avatarHint);
            dl->AddText(fR, Sx(13.0f), ImVec2(txtX, cardPos.y + Sx(36.0f)),
                        ImGui::GetColorU32(ImGuiCol_TextDisabled), subHint);
            dl->PopClipRect();

            ImGui::SetCursorScreenPos(ImVec2(cardPos.x + ImGui::GetContentRegionAvail().x - editW,
                                             cardPos.y + (cardInnerH - editH) * 0.5f));
            if (DrawGlassButton(app, str.editNameBtn, ImVec2(editW, editH), BtnStyle::Secondary)) {
                app.editingProfileName = true;
                app.typeToPage = false;
                app.mode = DeckMode::Keyboard;
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        ImGui::Dummy(ImVec2(0.0f, Sx(6.0f)));

        // Card: Language
        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild("CardLang", ImVec2(availW, Sx(82.0f)), true, ImGuiWindowFlags_NoScrollbar);
        ImGui::Text("%s", str.languageLbl);
        float halfW = (ImGui::GetContentRegionAvail().x - Sx(8.0f)) * 0.5f;
        if (optBtn("Português (BR)", app.lang == Lang::PtBr, halfW)) {
            app.lang = Lang::PtBr;
            app.applySettingsToAllTabs(false);
            app.saveSettings();
        }
        ImGui::SameLine(0.0f, Sx(8.0f));
        if (optBtn("English", app.lang == Lang::En, halfW)) {
            app.lang = Lang::En;
            app.applySettingsToAllTabs(false);
            app.saveSettings();
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        ImGui::Dummy(ImVec2(0.0f, Sx(6.0f)));

        // Card: Bottom Screen Auto-Off Timeout (15s / 30s / 1 min / Never)
        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild("CardAutoOff", ImVec2(availW, Sx(82.0f)), true, ImGuiWindowFlags_NoScrollbar);
        ImGui::Text("%s", str.autoOffLbl);
        float qW = (ImGui::GetContentRegionAvail().x - Sx(18.0f)) / 4.0f;
        struct OffOpt { const char* lbl; int sec; };
        const OffOpt kOffs[4] = {
            {"15s", 15},
            {"30s", 30},
            {"1 min", 60},
            {str.autoOffNever, 0}
        };
        for (int i = 0; i < 4; ++i) {
            if (i > 0) ImGui::SameLine(0.0f, Sx(6.0f));
            if (optBtn(kOffs[i].lbl, app.bottomAutoOffSec == kOffs[i].sec, qW)) {
                app.bottomAutoOffSec = kOffs[i].sec;
                app.lastBottomTouchMs = SDL_GetTicks();
                app.saveSettings();
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        ImGui::Dummy(ImVec2(0.0f, Sx(6.0f)));

        // Card: Double-tap to wake bottom screen
        if (toggleCard("CardDtapWake", "##dtap_wake_sw", str.dtapWakeTitle, str.dtapWakeDesc, &app.doubleTapWake)) {
            app.saveSettings();
        }

        ImGui::Dummy(ImVec2(0.0f, Sx(6.0f)));

        // Card: Exit browser (safely moved here from Row 1!)
        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild("CardExit", ImVec2(availW, Sx(102.0f)), true, ImGuiWindowFlags_NoScrollbar);
        ImGui::Text("%s", str.exitSectionLbl);
        ImGui::TextDisabled("%s", str.exitHint);
        ImGui::Dummy(ImVec2(0.0f, Sx(2.0f)));
        if (DrawGlassButton(app, str.exitBrowserBtn, ImVec2(ImGui::GetContentRegionAvail().x, Sx(36.0f)), BtnStyle::Danger)) {
            app.running = false;
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    } else if (app.settingsSec == SettingsSection::Appearance) {
        sectionHeading(str.secAppearance);

        // Card: 3 Themes (Zen Dark / Pure Black / Zen Light)
        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild("CardTheme", ImVec2(availW, Sx(82.0f)), true, ImGuiWindowFlags_NoScrollbar);
        ImGui::Text("%s", str.themeLbl);
        float thirdW = (ImGui::GetContentRegionAvail().x - Sx(12.0f)) / 3.0f;
        if (optBtn(str.themeZenDark, app.theme == ThemeMode::ZenDark, thirdW)) {
            app.theme = ThemeMode::ZenDark;
            app.themeDirty = true; // Applied outside PushStyleColor so PopStyleColor never restores old dark ChildBg!
            app.saveSettings();
        }
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (optBtn(str.themePureBlack, app.theme == ThemeMode::PureBlack, thirdW)) {
            app.theme = ThemeMode::PureBlack;
            app.themeDirty = true;
            app.saveSettings();
        }
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (optBtn(str.themeLight, app.theme == ThemeMode::ZenLight, thirdW)) {
            app.theme = ThemeMode::ZenLight;
            app.themeDirty = true;
            app.saveSettings();
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        ImGui::Dummy(ImVec2(0.0f, Sx(6.0f)));

        // Card: Liquid Glass vs Flat Buttons Toggle!
        if (toggleCard("CardGlass", "##glass_sw", str.glassTitle, str.glassDesc, &app.glassButtons)) {
            app.saveSettings();
        }

        ImGui::Dummy(ImVec2(0.0f, Sx(6.0f)));

        // Card: 8 Accent Swatches (2 rows of 4)
        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild("CardAccent", ImVec2(availW, Sx(126.0f)), true, ImGuiWindowFlags_NoScrollbar);
        ImGui::Text("%s", str.accentLbl);
        float swW = (ImGui::GetContentRegionAvail().x - Sx(18.0f)) / 4.0f;
        for (int i = 0; i < kAccentCount; ++i) {
            if (i % 4 != 0) ImGui::SameLine(0.0f, Sx(6.0f));
            const bool isSelected = (i == app.accentIdx);
            ImGui::PushID(1000 + i);
            ImGui::PushStyleColor(ImGuiCol_Button, kAccents[i].color);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kAccents[i].color);
            ImGui::PushStyleColor(ImGuiCol_Text, kAccents[i].textOnAccent);
            if (isSelected) {
                ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.5f);
                ImGui::PushStyleColor(ImGuiCol_Border, dark ? ImVec4(1, 1, 1, 1) : ImVec4(0.1f, 0.1f, 0.12f, 1));
            }
            const char* nm = (app.lang == Lang::PtBr) ? kAccents[i].namePt : kAccents[i].nameEn;
            if (ImGui::Button(nm, ImVec2(swW, btnH))) {
                app.accentIdx = i;
                app.themeDirty = true;
                app.saveSettings();
            }
            if (isSelected) {
                ImGui::PopStyleColor();
                ImGui::PopStyleVar();
            }
            ImGui::PopStyleColor(3);
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    } else if (app.settingsSec == SettingsSection::Browsing) {
        sectionHeading(str.secBrowsing);

        // Card: Custom New Tab Start Page toggle
        if (toggleCard("CardStartPage", "##startpage_sw", str.startPageTitle, str.startPageDesc, &app.useStartPage)) {
            app.saveSettings();
        }

        ImGui::Dummy(ImVec2(0.0f, Sx(6.0f)));

        // Card: Mobile vs Desktop
        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild("CardMode", ImVec2(availW, Sx(82.0f)), true, ImGuiWindowFlags_NoScrollbar);
        ImGui::Text("%s", str.modeLbl);
        float halfW = (ImGui::GetContentRegionAvail().x - Sx(8.0f)) * 0.5f;
        if (optBtn(str.modeMobile, app.mobileMode, halfW)) {
            app.mobileMode = true;
            app.applySettingsToAllTabs(true);
            app.saveSettings();
        }
        ImGui::SameLine(0.0f, Sx(8.0f));
        if (optBtn(str.modeDesktop, !app.mobileMode, halfW)) {
            app.mobileMode = false;
            app.applySettingsToAllTabs(true);
            app.saveSettings();
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        ImGui::Dummy(ImVec2(0.0f, Sx(6.0f)));

        // Card: YouTube Max Quality (H.264 30fps cap)
        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild("CardYtQual", ImVec2(availW, Sx(106.0f)), true, ImGuiWindowFlags_NoScrollbar);
        ImGui::Text("%s", str.ytQualLbl);
        ImGui::TextDisabled("%s", str.ytQualHint);
        float yqW = (ImGui::GetContentRegionAvail().x - Sx(12.0f)) / 3.0f;
        if (optBtn(str.ytQual360, app.videoQuality == VideoQuality::Cap360p, yqW)) {
            app.videoQuality = VideoQuality::Cap360p;
            app.applyAdBlockState();
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView) webkit_web_view_reload(app.currentTab()->webView);
        }
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (optBtn(str.ytQual480, app.videoQuality == VideoQuality::Cap480p, yqW)) {
            app.videoQuality = VideoQuality::Cap480p;
            app.applyAdBlockState();
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView) webkit_web_view_reload(app.currentTab()->webView);
        }
        ImGui::SameLine(0.0f, Sx(6.0f));
        if (optBtn(str.ytQualAuto, app.videoQuality == VideoQuality::Auto, yqW)) {
            app.videoQuality = VideoQuality::Auto;
            app.applyAdBlockState();
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView) webkit_web_view_reload(app.currentTab()->webView);
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        ImGui::Dummy(ImVec2(0.0f, Sx(6.0f)));

        // Card: Performance / Lite Mode (disables heavy CSS blur/shadows/animations)
        if (toggleCard("CardLiteMode", "##litemode_sw", str.liteModeTitle, str.liteModeDesc, &app.liteMode)) {
            app.applyAdBlockState();
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView && !app.currentTab()->url.empty()) {
                webkit_web_view_reload(app.currentTab()->webView);
            }
        }

        ImGui::Dummy(ImVec2(0.0f, Sx(6.0f)));

        // Card: 4K Image Resolution Limiter (<= 800px)
        if (toggleCard("CardImgOpt", "##imgopt_sw", str.imgOptTitle, str.imgOptDesc, &app.limitImages)) {
            app.applyAdBlockState();
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView && !app.currentTab()->url.empty()) {
                webkit_web_view_reload(app.currentTab()->webView);
            }
        }

        ImGui::Dummy(ImVec2(0.0f, Sx(6.0f)));

        // Card: Video Aspect Ratio (Fit / 14:9 / Crop / Stretch)
        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild("CardAspect", ImVec2(availW, Sx(146.0f)), true, ImGuiWindowFlags_NoScrollbar);
        ImGui::Text("%s", str.aspectLbl);
        ImGui::TextDisabled("%s", str.aspectHint);
        float aHalfW = (ImGui::GetContentRegionAvail().x - Sx(8.0f)) * 0.5f;
        static const VideoAspect kAspects[4] = {
            VideoAspect::Fit, VideoAspect::Zoom14_9, VideoAspect::Crop, VideoAspect::Stretch
        };
        for (int i = 0; i < 4; ++i) {
            if (i % 2 == 1) ImGui::SameLine(0.0f, Sx(8.0f));
            if (optBtn(VideoAspectLabel(kAspects[i], app.lang), app.videoAspect == kAspects[i], aHalfW)) {
                app.videoAspect = kAspects[i];
                app.saveSettings();
                app.applyVideoAspectToAllTabs();
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        ImGui::Dummy(ImVec2(0.0f, Sx(6.0f)));

        // Card: Search Engine
        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild("CardSearch", ImVec2(availW, Sx(122.0f)), true, ImGuiWindowFlags_NoScrollbar);
        ImGui::Text("%s", str.searchLbl);
        float sHalfW = (ImGui::GetContentRegionAvail().x - Sx(8.0f)) * 0.5f;
        struct SearchOpt { const char* lbl; SearchEngine eng; };
        static const SearchOpt kEngines[4] = {
            {"DuckDuckGo Lite", SearchEngine::DdgLite},
            {"DuckDuckGo",      SearchEngine::DuckDuckGo},
            {"Google",          SearchEngine::Google},
            {"Brave Search",    SearchEngine::Brave}
        };
        for (int i = 0; i < 4; ++i) {
            if (i % 2 == 1) ImGui::SameLine(0.0f, Sx(8.0f));
            if (optBtn(kEngines[i].lbl, app.searchEngine == kEngines[i].eng, sHalfW)) {
                app.searchEngine = kEngines[i].eng;
                app.saveSettings();
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        ImGui::Dummy(ImVec2(0.0f, Sx(6.0f)));

        // Card: Default Zoom
        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild("CardZoom", ImVec2(availW, Sx(82.0f)), true, ImGuiWindowFlags_NoScrollbar);
        ImGui::Text("%s", str.defaultZoomLbl);
        float qW = (ImGui::GetContentRegionAvail().x - Sx(18.0f)) / 4.0f;
        static const int kZooms[4] = {70, 80, 90, 100};
        for (int i = 0; i < 4; ++i) {
            if (i > 0) ImGui::SameLine(0.0f, Sx(6.0f));
            char zb[16];
            std::snprintf(zb, sizeof(zb), "%d%%", kZooms[i]);
            if (optBtn(zb, app.defaultZoomPct == kZooms[i], qW)) {
                app.queueZoomChange(kZooms[i]);
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    } else if (app.settingsSec == SettingsSection::Privacy) {
        sectionHeading(str.secPrivacy);

        // Card: AdBlock with Zen Toggle Switch
        if (toggleCard("CardAdBlock", "##adblock_sw", str.adBlockTitle, str.adBlockDesc, &app.adBlockEnabled)) {
            app.applyAdBlockState();
            app.saveSettings();
            if (!app.tabs.empty() && app.currentTab()->webView && !app.currentTab()->url.empty()) {
                webkit_web_view_reload(app.currentTab()->webView);
            }
        }

        ImGui::Dummy(ImVec2(0.0f, Sx(6.0f)));

        // Card: Clear cache & cookies
        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild("CardClear", ImVec2(availW, Sx(84.0f)), true, ImGuiWindowFlags_NoScrollbar);
        if (ImGui::Button(str.clearDataBtn, ImVec2(ImGui::GetContentRegionAvail().x, Sx(38.0f)))) {
            if (app.dataManager) {
                webkit_website_data_manager_clear(
                    app.dataManager,
                    static_cast<WebKitWebsiteDataTypes>(WEBKIT_WEBSITE_DATA_ALL),
                    0, nullptr, nullptr, nullptr
                );
            }
            std::error_code ec;
            fs::remove_all(app.dataDir + "/webdata", ec);
            fs::remove(app.dataDir + "/cookies.sqlite", ec);
            fs::remove(app.dataDir + "/cookies.sqlite-wal", ec);
            fs::remove(app.dataDir + "/cookies.sqlite-shm", ec);
            if (!app.liveDataDir.empty()) {
                std::ofstream marker(app.liveDataDir + "/.cleared", std::ios::trunc);
                marker << "1\n";
            }
            app.clearedToastUntil = SDL_GetTicks() + 2500;
        }
        if (SDL_GetTicks() < app.clearedToastUntil) {
            ImGui::TextColored(acc.color, "%s", str.clearedMsg);
        } else {
            ImGui::TextDisabled("%s", (app.lang == Lang::PtBr)
                ? "Remove cookies, sessões de login e cache local."
                : "Clears cookies, login sessions, and local cache.");
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    } else if (app.settingsSec == SettingsSection::Controls) {
        sectionHeading(str.secControls);

        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild("CardCtrl", ImVec2(availW, Sx(242.0f)), true, ImGuiWindowFlags_NoScrollbar);
        struct BindRow { const char* btn; const char* pt; const char* en; };
        static const BindRow kBinds[] = {
            {"Y",        "Play / Pausar vídeo",                  "Play / Pause video"},
            {"X",        "Entrar / Sair da Tela Cheia",          "Toggle Fullscreen"},
            {"B",        "Sair da Tela Cheia ou Voltar página",  "Exit Fullscreen / Go Back"},
            {"◀ / ▶",   "Voltar 10s / Avançar 10s no vídeo",    "Seek -10s / +10s"},
            {"▲ / ▼",   "Rolar página para cima / baixo",       "Scroll page up / down"},
            {"L1 / R1",  "Alternar entre abas abertas",          "Switch open tabs"},
            {"L2",       "Modo Cinema (apaga tela de baixo)",    "Cinema Mode (bottom screen off)"},
            {"R2",       "Alternar proporção (Fit/14:9/Crop/Stretch)", "Cycle video aspect ratio"},
            {"SELECT",   "Fechar o navegador",                   "Exit browser"}
        };
        for (const auto& b : kBinds) {
            ImGui::TextColored(acc.color, "%-8s", b.btn);
            ImGui::SameLine(Sx(88.0f));
            ImGui::TextUnformatted((app.lang == Lang::PtBr) ? b.pt : b.en);
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    } else {
        sectionHeading(str.secAbout);

        ImGui::PushStyleColor(ImGuiCol_ChildBg, cardBg);
        ImGui::BeginChild("CardAbout", ImVec2(availW, Sx(186.0f)), true, ImGuiWindowFlags_NoScrollbar);
        if (app.fontBold) ImGui::PushFont(app.fontBold);
        ImGui::Text("BananaBrowser %s", kAppVersion);
        if (app.fontBold) ImGui::PopFont();
        ImGui::TextDisabled("%s", (app.lang == Lang::PtBr)
            ? "Navegador dual-screen nativo para BananaOS (RG DS / RG DS+)"
            : "Native dual-screen browser for BananaOS (RG DS / RG DS+)");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::Text("Engine: WPE WebKit %u.%u.%u (%s)",
                    webkit_get_major_version(), webkit_get_minor_version(), webkit_get_micro_version(),
                    app.useEgl ? "HW EGL/DMA-BUF" : "SHM");
        ImGui::Text("GPU: %s", app.glRendererStr.c_str());
        ImGui::Text("Display: %dx%d (x2) | Scale: %.2fx", g_panelW, g_panelH, g_uiScale);
        ImGui::Text("RAM: %zu MB", app.totalRamMb);
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    ImGui::EndChild();
}

void DrawBottomScreen(AppState& app) {
    if (app.cinemaMode) return; // Skip bottom UI work completely while bottom screen is off!

    const auto& str = S(app.lang);
    const auto& acc = kAccents[app.accentIdx];
    const bool dark = app.isDarkUi();

    ImGui::SetNextWindowPos(ImVec2(static_cast<float>(g_panelW), 0.0f));
    ImGui::SetNextWindowSize(ImVec2(static_cast<float>(g_panelW), static_cast<float>(g_panelH)));

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoScrollbar;
    ImGui::Begin("BottomScreen", nullptr, flags);

    WebTab* tab = app.currentTab();
    float navH = Sx(38.0f);
    ImDrawList* winDl = ImGui::GetWindowDrawList();

    // Row 1: Navigation + URL Bar (accent border when keyboard focused on URL) + Clear + Vector Star + Status Pill (Battery + Clock)
    if (DrawGlassButton(app, "◀", ImVec2(Sx(34), navH)) && tab->webView && webkit_web_view_can_go_back(tab->webView)) {
        webkit_web_view_go_back(tab->webView);
    }
    ImGui::SameLine(0.0f, Sx(5.0f));
    if (DrawGlassButton(app, "▶", ImVec2(Sx(34), navH)) && tab->webView && webkit_web_view_can_go_forward(tab->webView)) {
        webkit_web_view_go_forward(tab->webView);
    }
    ImGui::SameLine(0.0f, Sx(5.0f));
    if (DrawGlassButton(app, "↻", ImVec2(Sx(34), navH)) && tab->webView && !tab->url.empty()) {
        webkit_web_view_reload(tab->webView);
    }
    ImGui::SameLine(0.0f, Sx(6.0f));

    // Exact dynamic calculation so Status Pill sits flush with the right margin!
    const float clearW = Sx(32.0f);
    const float starW = Sx(38.0f);
    const float statusPillW = (app.battery.percent >= 0) ? Sx(132.0f) : Sx(66.0f);
    const float rightGroupW = clearW + Sx(5.0f) + starW + Sx(5.0f) + statusPillW;
    float urlW = std::max(Sx(110.0f), ImGui::GetContentRegionAvail().x - rightGroupW - Sx(5.0f));

    // Highlight URL bar border in accent color when keyboard is typing into URL bar (replaces removed "Page" pill!)
    const bool urlFocused = (!app.typeToPage && !app.editingProfileName && app.mode == DeckMode::Keyboard);
    float inputPadY = std::max(1.0f, (navH - ImGui::GetFontSize()) * 0.5f);
    ImVec2 urlMin = ImGui::GetCursorScreenPos();
    ImGui::SetNextItemWidth(urlW);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(Sx(10.0f), inputPadY));
    if (urlFocused) {
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(acc.color.x, acc.color.y, acc.color.z, 0.85f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, Sx(1.5f));
    }
    if (ImGui::InputText("##url", app.urlBuf, sizeof(app.urlBuf), ImGuiInputTextFlags_EnterReturnsTrue)) {
        app.editingProfileName = false;
        app.navigate(app.urlBuf);
    }
    if (ImGui::IsItemClicked() || ImGui::IsItemActivated()) {
        app.editingProfileName = false;
        app.typeToPage = false;
        app.mode = DeckMode::Keyboard;
    }
    if (urlFocused) {
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }
    ImGui::PopStyleVar();

    // Zen Browser-style translucent glow progress bar directly inside the URL bar!
    if (tab->loading && tab->loadProgress > 0.01 && tab->loadProgress < 0.995) {
        ImVec2 urlMax = ImGui::GetItemRectMax();
        float progW = (urlMax.x - urlMin.x - 2.0f) * static_cast<float>(std::clamp(tab->loadProgress, 0.06, 1.0));
        ImU32 colLeft  = ImGui::ColorConvertFloat4ToU32(ImVec4(acc.color.x, acc.color.y, acc.color.z, 0.05f));
        ImU32 colRight = ImGui::ColorConvertFloat4ToU32(ImVec4(acc.color.x, acc.color.y, acc.color.z, 0.36f));
        ImU32 colEdge  = ImGui::ColorConvertFloat4ToU32(ImVec4(acc.color.x, acc.color.y, acc.color.z, 0.92f));
        winDl->PushClipRect(ImVec2(urlMin.x + 1.0f, urlMin.y + 1.0f),
                            ImVec2(urlMax.x - 1.0f, urlMax.y - 1.0f), true);
        winDl->AddRectFilledMultiColor(
            ImVec2(urlMin.x + 1.0f, urlMin.y + 1.0f),
            ImVec2(urlMin.x + 1.0f + progW, urlMax.y - 1.0f),
            colLeft, colRight, colRight, colLeft
        );
        winDl->AddRectFilled(
            ImVec2(urlMin.x + 3.0f, urlMax.y - Sx(3.0f)),
            ImVec2(urlMin.x + 1.0f + progW, urlMax.y - 1.0f),
            colEdge, Sx(2.0f)
        );
        winDl->PopClipRect();
    }

    ImGui::SameLine(0.0f, Sx(5.0f));
    if (DrawGlassButton(app, "✕##clear_url", ImVec2(clearW, navH))) {
        app.urlBuf[0] = '\0';
        app.editingProfileName = false;
        app.typeToPage = false;
        app.mode = DeckMode::Keyboard;
    }

    // Crisp Vector Star Bookmark Button (filled gold/accent when current site is already bookmarked!)
    ImGui::SameLine(0.0f, Sx(5.0f));
    {
        bool isBookmarked = false;
        if (!tab->url.empty()) {
            for (const auto& b : app.bookmarks) {
                if (b.url == tab->url) { isBookmarked = true; break; }
            }
        }
        ImVec2 starPos = ImGui::GetCursorScreenPos();
        if (DrawGlassButton(app, "##star_bm", ImVec2(starW, navH))) {
            if (!isBookmarked && !tab->url.empty()) {
                app.bookmarks.push_back({tab->title.empty() ? ExtractDomain(tab->url) : tab->title, tab->url});
                app.saveBookmarks();
            }
            app.mode = DeckMode::Library;
            app.libSub = LibrarySubTab::Bookmarks;
        }
        ImU32 starCol = isBookmarked ? ImGui::ColorConvertFloat4ToU32(acc.color) : ImGui::GetColorU32(ImGuiCol_Text);
        DrawStarIcon(winDl, ImVec2(starPos.x + starW * 0.5f, starPos.y + navH * 0.5f), Sx(9.2f), starCol, isBookmarked);
    }

    // Permanent Zen Status Pill (Drawn Battery Icon + % + Clock) right beside Star in Row 1!
    ImGui::SameLine(0.0f, Sx(5.0f));
    {
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImVec4 pillBase = (app.theme == ThemeMode::PureBlack)
                              ? ImVec4(0.07f, 0.07f, 0.085f, 1.0f)
                              : (dark ? ImVec4(0.12f, 0.12f, 0.138f, 1.0f) : ImVec4(0.96f, 0.96f, 0.98f, 1.0f));
        DrawLiquidGlassRect(winDl, p, ImVec2(p.x + statusPillW, p.y + navH), Sx(9.0f), pillBase, dark, false, app.glassButtons);

        ImU32 txtCol = ImGui::GetColorU32(ImGuiCol_Text);
        float curX = p.x + Sx(9.0f);
        if (app.battery.percent >= 0) {
            float batW = Sx(21.0f), batH = Sx(12.0f);
            DrawBatteryIcon(winDl, ImVec2(curX, p.y + (navH - batH) * 0.5f),
                            batW, batH, app.battery.percent, app.battery.charging, dark);
            curX += batW + Sx(5.0f);

            char pctBuf[16];
            std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", app.battery.percent);
            ImVec2 pctSz = ImGui::CalcTextSize(pctBuf);
            winDl->AddText(ImVec2(curX, p.y + (navH - pctSz.y) * 0.5f), txtCol, pctBuf);
            curX += pctSz.x + Sx(7.0f);

            winDl->AddCircleFilled(ImVec2(curX, p.y + navH * 0.5f), Sx(1.6f), ImGui::GetColorU32(ImGuiCol_TextDisabled));
            curX += Sx(6.0f);
        }

        ImVec2 clkSz = ImGui::CalcTextSize(app.clockStr.c_str());
        float clkX = (app.battery.percent >= 0) ? curX : (p.x + (statusPillW - clkSz.x) * 0.5f);
        winDl->AddText(ImVec2(clkX, p.y + (navH - clkSz.y) * 0.5f), txtCol, app.clockStr.c_str());

        ImGui::Dummy(ImVec2(statusPillW, navH));
    }

    // Row 2: Liquid Glass Rounded Tabs with Favicons & Accent Glow Border + Touch Drag Scroll!
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("TabsBar", ImVec2(0, Sx(46)), false, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    HandleTouchDragScroll(app, false, true);
    const float tabH = Sx(40.0f);
    for (int i = 0; i < static_cast<int>(app.tabs.size()); ++i) {
        if (i > 0) ImGui::SameLine(0.0f, Sx(6.0f));
        bool active = (i == app.activeTabIdx);

        ImGui::PushID(app.tabs[i]->id);
        ImVec2 pos = ImGui::GetCursorScreenPos();
        float tabW = Sx(154.0f);

        if (ImGui::InvisibleButton("##tab_btn", ImVec2(tabW, tabH))) {
            app.activeTabIdx = i;
            app.editingProfileName = false;
            app.syncUrlBuf();
            app.updateTabActivityStates();
            app.saveSession();
        }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec4 tabBase = active
                             ? (dark ? MixColor(ImVec4(0.18f, 0.18f, 0.21f, 1.0f), acc.color, 0.20f)
                                     : MixColor(ImVec4(1.0f, 1.0f, 1.0f, 1.0f), acc.color, 0.12f))
                             : ImGui::GetStyleColorVec4(ImGuiCol_Button);
        DrawLiquidGlassRect(dl, pos, ImVec2(pos.x + tabW, pos.y + tabH), Sx(9.0f),
                            tabBase, dark, false, app.glassButtons, active ? &acc.color : nullptr);

        DrawFaviconAt(app, dl, app.tabs[i]->url,
                      ImVec2(pos.x + Sx(9.0f), pos.y + (tabH - Sx(20.0f)) * 0.5f), Sx(20.0f));
        std::string rawLbl = app.tabs[i]->hibernated ? ("☾ " + app.tabs[i]->title) : app.tabs[i]->title;
        std::string lbl = TruncateUtf8(rawLbl, 13);
        ImVec2 ts = ImGui::CalcTextSize(lbl.c_str());
        dl->AddText(ImVec2(pos.x + Sx(35.0f), pos.y + (tabH - ts.y) * 0.5f),
                    ImGui::GetColorU32(active ? ImGuiCol_Text : ImGuiCol_TextDisabled), lbl.c_str());

        if (app.tabs.size() > 1) {
            ImGui::SameLine(0.0f, Sx(3.0f));
            if (DrawGlassButton(app, "✕##close_tab", ImVec2(Sx(28.0f), tabH))) {
                app.closeTab(i);
                ImGui::PopID();
                break;
            }
        }
        ImGui::PopID();
    }
    ImGui::SameLine(0.0f, Sx(6.0f));
    if (DrawGlassButton(app, "+##new_tab", ImVec2(Sx(40.0f), tabH))) {
        app.newTab();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // Row 3: Spacious Mode Switcher [Teclado] [Biblioteca] [⚙] (with crisp large vector gear!)
    const float row3H = Sx(35.0f);
    const float gearW = Sx(52.0f);
    const float fullW = ImGui::GetContentRegionAvail().x;
    const float modeW = (fullW - gearW - Sx(12.0f)) * 0.5f;

    auto modeBtn = [&](const char* name, DeckMode m, float w) {
        bool active = (app.mode == m);
        if (DrawGlassButton(app, name, ImVec2(w, row3H), active ? BtnStyle::Primary : BtnStyle::Secondary)) {
            app.mode = m;
        }
    };

    modeBtn(str.tabKeyboard, DeckMode::Keyboard, modeW);
    ImGui::SameLine(0.0f, Sx(6.0f));
    modeBtn(str.tabLibrary, DeckMode::Library, modeW);
    ImGui::SameLine(0.0f, Sx(6.0f));
    {
        bool active = (app.mode == DeckMode::Settings);
        ImVec2 gPos = ImGui::GetCursorScreenPos();
        if (DrawGlassButton(app, "##settings_btn", ImVec2(gearW, row3H), active ? BtnStyle::Primary : BtnStyle::Secondary)) {
            app.mode = DeckMode::Settings;
        }
        ImU32 gearCol = active ? ImGui::ColorConvertFloat4ToU32(acc.textOnAccent) : ImGui::GetColorU32(ImGuiCol_Text);
        DrawGearIcon(winDl, ImVec2(gPos.x + gearW * 0.5f, gPos.y + row3H * 0.5f), Sx(8.8f), gearCol);
    }

    // Row 4: Dynamic Deck Area (explicitly push theme ChildBg every frame so theme colors can NEVER invert!)
    ImVec4 deckBg = (app.theme == ThemeMode::PureBlack)
                        ? ImVec4(0.047f, 0.047f, 0.055f, 1.00f)
                        : (dark ? ImVec4(0.114f, 0.114f, 0.125f, 1.00f)
                                : ImVec4(0.905f, 0.905f, 0.922f, 1.00f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, deckBg);
    ImGui::BeginChild("DeckArea", ImVec2(0, 0), true, ImGuiWindowFlags_NoScrollbar);
    if (app.mode == DeckMode::Keyboard) DrawKeyboard(app);
    else if (app.mode == DeckMode::Library) DrawLibrary(app);
    else DrawSettings(app);
    ImGui::EndChild();
    ImGui::PopStyleColor();

    ImGui::End();
}

void LoadFonts(AppState& app) {
    ImGuiIO& io = ImGui::GetIO();
    static ImVector<ImWchar> ranges;
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(io.Fonts->GetGlyphRangesDefault());
    static const ImWchar kLatinExt[] = { 0x00A0, 0x00FF, 0 };
    builder.AddRanges(kLatinExt);
    builder.AddText("◀▶▲▼↻★⚙✕⌫⇧−+•…☾↓◈◎◆▣—");
    builder.BuildRanges(&ranges);

    const char* regPath = "./fonts/DejaVuSans.ttf";
    const char* boldPath = "./fonts/DejaVuSans-Bold.ttf";
    if (fs::exists(regPath)) {
        app.fontRegular = io.Fonts->AddFontFromFileTTF(regPath, Sx(16.0f), nullptr, ranges.Data);
        if (fs::exists(boldPath)) {
            app.fontBold = io.Fonts->AddFontFromFileTTF(boldPath, Sx(19.0f), nullptr, ranges.Data);
            app.fontKeys = io.Fonts->AddFontFromFileTTF(boldPath, Sx(21.0f), nullptr, ranges.Data);
        } else {
            app.fontBold = app.fontRegular;
            app.fontKeys = io.Fonts->AddFontFromFileTTF(regPath, Sx(21.0f), nullptr, ranges.Data);
        }
        io.FontDefault = app.fontRegular;
    } else {
        app.fontRegular = io.Fonts->AddFontDefault();
        app.fontBold = app.fontRegular;
        app.fontKeys = app.fontRegular;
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
    std::string webCacheDir = "/tmp/banana-browser-cache/webcache";
    fs::create_directories(webDataDir);
    fs::create_directories(webCacheDir);
    if (!headlessTest) {
        std::error_code ec;
        fs::remove_all(app.dataDir + "/webcache", ec);
        app.cpuBoost.init();
    }

    auto initWebContext = [&]() {
        // Adaptive MemoryPressureSettings: protects both 3 GB RG DS and 1 GB RG DS+ from OOM/swap
        app.totalRamMb = GetTotalRamMb();
        WebKitMemoryPressureSettings* mps = webkit_memory_pressure_settings_new();
        unsigned int limitMb = (app.totalRamMb <= 1536) ? 512u : 1100u;
        webkit_memory_pressure_settings_set_memory_limit(mps, limitMb);
        webkit_memory_pressure_settings_set_strict_threshold(mps, 0.75);
        webkit_memory_pressure_settings_set_conservative_threshold(mps, 0.50);
        webkit_memory_pressure_settings_set_kill_threshold(mps, 0.0);
        webkit_network_session_set_memory_pressure_settings(mps);
        webkit_memory_pressure_settings_free(mps);
        std::fprintf(stderr, "[mem] TotalRAM=%zuMB -> WebKit %u.%u.%u soft limit=%uMB\n",
                     app.totalRamMb,
                     webkit_get_major_version(), webkit_get_minor_version(), webkit_get_micro_version(),
                     limitMb);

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

        app.webContext = webkit_web_context_new();
        webkit_web_context_set_cache_model(app.webContext, WEBKIT_CACHE_MODEL_WEB_BROWSER);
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
                    if (url.rfind("https://", 0) == 0 && url.find("googleusercontent.com") != std::string::npos) {
                        std::fprintf(stderr, "[avatar] Detected Google profile photo: %s\n", url.c_str());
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
            app.filterStore, "banana-adblock-014", ruleBytes, nullptr,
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
        app.applyAdBlockState();

        app.soupSession = soup_session_new();
        app.loadLocalAvatar();
        app.loadBookmarks();
        app.loadHistory();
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
    std::fprintf(stderr, "[display] Dynamic geometry: total=%dx%d panel=%dx%d uiScale=%.2f\n",
                 g_totalW, g_panelH, g_panelW, g_panelH, g_uiScale);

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

        // Update clock, battery & background tab hibernation every 10 seconds
        if (now - app.lastSysPollMs >= 10000) {
            app.lastSysPollMs = now;
            app.clockStr = GetClockText();
            app.battery = ReadBatteryStatus();
            app.hibernateInactiveTabs();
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

        // Smartphone kinetic momentum scrolling on top screen
        if (!app.topTouchActive && (std::abs(app.scrollVelX) > 0.6f || std::abs(app.scrollVelY) > 0.6f)) {
            app.dispatchSmoothScroll(app.scrollVelX, app.scrollVelY);
            app.scrollVelX *= 0.91f;
            app.scrollVelY *= 0.91f;
            if (std::abs(app.scrollVelX) <= 0.6f) app.scrollVelX = 0.0f;
            if (std::abs(app.scrollVelY) <= 0.6f) app.scrollVelY = 0.0f;
            app.lastActivityMs = now;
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
            MarkUserActivity(app);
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
                switch (event.cbutton.button) {
                    case SDL_CONTROLLER_BUTTON_BACK:
                        app.running = false;
                        break;
                    case SDL_CONTROLLER_BUTTON_Y:
                        app.runPageJs(
                            "(()=>{var v=document.querySelector('video');if(!v)return;if(v.paused)v.play();else v.pause();})();"
                        );
                        break;
                    case SDL_CONTROLLER_BUTTON_X:
                        app.toggleFullscreenNow();
                        break;
                    case SDL_CONTROLLER_BUTTON_B:
                        if (app.isFullscreen) {
                            app.exitFullscreenNow();
                        } else if (app.currentTab()->webView && webkit_web_view_can_go_back(app.currentTab()->webView)) {
                            webkit_web_view_go_back(app.currentTab()->webView);
                        }
                        break;
                    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:
                        app.runPageJs("(()=>{var v=document.querySelector('video');if(v)v.currentTime=Math.max(0,v.currentTime-10);})();");
                        break;
                    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:
                        app.runPageJs("(()=>{var v=document.querySelector('video');if(v)v.currentTime=Math.min(v.duration||1e9,v.currentTime+10);})();");
                        break;
                    case SDL_CONTROLLER_BUTTON_DPAD_UP:
                        app.dispatchSmoothScroll(0.0, 120.0);
                        break;
                    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:
                        app.dispatchSmoothScroll(0.0, -120.0);
                        break;
                    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:
                        app.activeTabIdx = (app.activeTabIdx - 1 + static_cast<int>(app.tabs.size())) % static_cast<int>(app.tabs.size());
                        app.syncUrlBuf();
                        app.updateTabActivityStates();
                        app.saveSession();
                        break;
                    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:
                        app.activeTabIdx = (app.activeTabIdx + 1) % static_cast<int>(app.tabs.size());
                        app.syncUrlBuf();
                        app.updateTabActivityStates();
                        app.saveSession();
                        break;
                    default:
                        break;
                }
            } else if (event.type == SDL_JOYBUTTONDOWN && !isManagedController[event.jbutton.which]) {
                // Direct fallback for BananaOS retrogame_joypad (Anbernic RG DS layout)
                switch (event.jbutton.button) {
                    case 0: // B (BTN_SOUTH)
                        if (app.isFullscreen) app.exitFullscreenNow();
                        else if (app.currentTab()->webView && webkit_web_view_can_go_back(app.currentTab()->webView)) {
                            webkit_web_view_go_back(app.currentTab()->webView);
                        }
                        break;
                    case 2: // X (BTN_NORTH)
                        app.toggleFullscreenNow();
                        break;
                    case 3: // Y (BTN_WEST)
                        app.runPageJs("(()=>{var v=document.querySelector('video');if(!v)return;if(v.paused)v.play();else v.pause();})();");
                        break;
                    case 4: // L1
                        app.activeTabIdx = (app.activeTabIdx - 1 + static_cast<int>(app.tabs.size())) % static_cast<int>(app.tabs.size());
                        app.syncUrlBuf(); app.updateTabActivityStates(); app.saveSession();
                        break;
                    case 5: // R1
                        app.activeTabIdx = (app.activeTabIdx + 1) % static_cast<int>(app.tabs.size());
                        app.syncUrlBuf(); app.updateTabActivityStates(); app.saveSession();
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
                    default:
                        break;
                }
            } else if (event.type == SDL_JOYHATMOTION && !isManagedController[event.jhat.which]) {
                Uint8 hv = event.jhat.value;
                if (hv & SDL_HAT_UP) app.dispatchSmoothScroll(0.0, 120.0);
                else if (hv & SDL_HAT_DOWN) app.dispatchSmoothScroll(0.0, -120.0);
                else if (hv & SDL_HAT_LEFT) app.runPageJs("(()=>{var v=document.querySelector('video');if(v)v.currentTime=Math.max(0,v.currentTime-10);})();");
                else if (hv & SDL_HAT_RIGHT) app.runPageJs("(()=>{var v=document.querySelector('video');if(v)v.currentTime=Math.min(v.duration||1e9,v.currentTime+10);})();");
            }
        }

        // Smart frame-rate pacing:
        // - Full 60fps immediately whenever a new web frame arrives or user touched/interacted recently
        // - ~22fps (44ms) while loading without touch so WPEWebProcess gets maximum CPU & Mali-G52 GPU bandwidth!
        // - ~8fps (120ms) when completely idle to save battery
        bool hasNewWebFrame = curTab->texDirty || curTab->eglImgDirty;
        bool isActivelyLoading = curTab->loading || curTab->startPageLoading;
        bool recentTouch = (now - app.lastActivityMs <= 220) || (now < app.topToastUntil);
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
        }

        int winW = g_totalW, winH = g_panelH;
        SDL_GetWindowSize(window, &winW, &winH);

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();

        DrawTopScreen(app);
        DrawBottomScreen(app);

        ImGui::Render();
        glViewport(0, 0, winW, winH);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(window);

        // VSync-paced frame_complete back to WPEWebProcess after buffer swap!
        for (WebTab* t : app.tabs) {
            if (t->needsFrameComplete && t->exportable) {
                t->needsFrameComplete = false;
                wpe_view_backend_exportable_fdo_dispatch_frame_complete(t->exportable);
            }
        }
    }

    app.cpuBoost.restore();
    if (app.cinemaMode) SetBottomBacklightPower(true);
    app.saveSession();

    for (auto& td : touchDevs) {
        if (td.fd >= 0) ::close(td.fd);
    }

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
    for (DownloadItem* d : app.downloads) delete d;

    if (app.adBlockFilter) webkit_user_content_filter_unref(app.adBlockFilter);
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
