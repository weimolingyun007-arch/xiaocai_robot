#include "display_node/display_window.hpp"
#include "defination/ble_status.hpp"
#include "qrcodegen-1.8.0/qrcodegen.hpp"

#include <X11/Xft/Xft.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <webp/demux.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace xiaocai_robot {
namespace {

constexpr int kMusicWidth = 736;
constexpr int kMusicCenter = 400;
constexpr int kButtonY = 410;
constexpr int kButtonWidth = 184;
constexpr int kButtonHeight = 54;
constexpr std::array<int, 3> kButtonX{80, 308, 536};
constexpr int kButtonIconOffset = 45;
constexpr int kButtonLabelOffset = 122;
constexpr int kVolumePanelLeft = 736;
constexpr int kVolumeX = 760;
constexpr int kVolumeTop = 194;
constexpr int kVolumeBottom = 344;
constexpr int kVolumeGestureTop = 120;
constexpr int kVolumeGestureBottom = 405;
constexpr double kVolumeVisibleSeconds = 1.4;
constexpr double kPi = 3.14159265358979323846;
constexpr int kDisplayWidth = 800;
constexpr int kDisplayHeight = 480;
constexpr int kStatusHeight = 40;
constexpr std::size_t kExpressionCacheBytes = 32 * 1024 * 1024;
constexpr std::size_t kMaxCachedFrames = 180;

struct ExpressionBounds {
  int left = kDisplayWidth;
  int top = kDisplayHeight;
  int right = 0;
  int bottom = 0;

  bool Empty() const { return left >= right || top >= bottom; }
  int Width() const { return right - left; }
  int Height() const { return bottom - top; }

  ExpressionBounds Union(const ExpressionBounds &other) const {
    if (Empty())
      return other;
    if (other.Empty())
      return *this;
    return {std::min(left, other.left), std::min(top, other.top),
            std::max(right, other.right), std::max(bottom, other.bottom)};
  }
};

struct ExpressionFrame {
  int end_ms;
  ExpressionBounds bounds;
  Pixmap pixmap;
};

double SteadySeconds() {
  return std::chrono::duration<double>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::string LocalClockText() {
  const std::time_t now = std::time(nullptr);
  std::tm local_time{};
  if (localtime_r(&now, &local_time) == nullptr)
    return "--:--";
  char text[32]{};
  if (std::strftime(text, sizeof(text), "%Y-%m-%d  %H:%M", &local_time) == 0)
    return "--:--";
  return text;
}

std::string FormatRate(double bytes_per_second) {
  char text[32]{};
  if (bytes_per_second < 1024.0) {
    std::snprintf(text, sizeof(text), "%.0fB/s", bytes_per_second);
  } else if (bytes_per_second < 1024.0 * 1024.0) {
    std::snprintf(text, sizeof(text), "%.1fK/s", bytes_per_second / 1024.0);
  } else {
    std::snprintf(text, sizeof(text), "%.1fM/s",
                  bytes_per_second / (1024.0 * 1024.0));
  }
  return text;
}

unsigned long ScaleChannel(std::uint8_t value, unsigned long mask) {
  if (mask == 0)
    return 0;
  const unsigned int shift = static_cast<unsigned int>(__builtin_ctzl(mask));
  const unsigned long maximum = mask >> shift;
  const unsigned long scaled =
      (static_cast<unsigned long>(value) * maximum + 127UL) / 255UL;
  return (scaled << shift) & mask;
}

struct XImageDeleter {
  void operator()(XImage *image) const { XDestroyImage(image); }
};
using XImagePtr = std::unique_ptr<XImage, XImageDeleter>;

XImagePtr CreateXImage(Display *display, Visual *visual, int depth) {
  XImage *image =
      XCreateImage(display, visual, static_cast<unsigned int>(depth), ZPixmap,
                   0, nullptr, 800, 480, 32, 0);
  if (!image)
    throw std::runtime_error("XCreateImage failed");
  XImagePtr owned_image(image);

  image->red_mask = visual->red_mask;
  image->green_mask = visual->green_mask;
  image->blue_mask = visual->blue_mask;
  image->data = static_cast<char *>(std::calloc(
      static_cast<std::size_t>(image->bytes_per_line), image->height));
  if (!image->data)
    throw std::bad_alloc();
  return owned_image;
}

ExpressionBounds FindExpressionBounds(const std::uint8_t *pixels) {
  ExpressionBounds bounds;
  for (int y = kStatusHeight; y < kDisplayHeight; ++y) {
    const auto *row = pixels + y * kDisplayWidth * 4;
    for (int x = 0; x < kDisplayWidth; ++x, row += 4) {
      if ((row[0] | row[1] | row[2]) == 0)
        continue;
      bounds.left = std::min(bounds.left, x);
      bounds.right = std::max(bounds.right, x + 1);
      bounds.top = std::min(bounds.top, y);
      bounds.bottom = y + 1;
    }
  }
  return bounds;
}

void CopyPixels(XImage &image, const std::uint8_t *pixels,
                const ExpressionBounds &bounds) {
  if (image.depth == 24 && image.bits_per_pixel == 32 &&
      image.byte_order == LSBFirst && image.red_mask == 0xff0000 &&
      image.green_mask == 0xff00 && image.blue_mask == 0xff) {
    // The decoder produces premultiplied BGRA. X11 ignores the padding byte.
    for (int y = bounds.top; y < bounds.bottom; ++y)
      std::memcpy(image.data + y * image.bytes_per_line + bounds.left * 4,
                  pixels + (y * image.width + bounds.left) * 4,
                  bounds.Width() * 4);
    return;
  }

  std::array<unsigned long, 256> red, green, blue;
  for (unsigned index = 0; index < red.size(); ++index) {
    red[index] = ScaleChannel(index, image.red_mask);
    green[index] = ScaleChannel(index, image.green_mask);
    blue[index] = ScaleChannel(index, image.blue_mask);
  }
  for (int y = bounds.top; y < bounds.bottom; ++y) {
    const auto *row = pixels + (y * image.width + bounds.left) * 4;
    for (int x = bounds.left; x < bounds.right; ++x, row += 4) {
      const unsigned long pixel = red[row[2]] | green[row[1]] | blue[row[0]];
      XPutPixel(&image, x, y, pixel);
    }
  }
}

using AnimationDecoder =
    std::unique_ptr<WebPAnimDecoder, decltype(&WebPAnimDecoderDelete)>;

} // namespace

struct DisplayWindow::State {
  State()
      : display(nullptr), window(0), graphics_context(nullptr), buffer(0),
        text_draw(nullptr), fonts{}, colors{}, color_count(0),
        music_mode(false), startup_mode(false), startup_indicators{},
        startup_animation_seconds(0.0), login_required(false),
        login_loading(false), clock_text(LocalClockText()) {}
  ~State();

  int TextWidth(const std::string &text, std::size_t font) const;
  std::string FitText(std::string text, std::size_t font, int width) const;
  void DrawText(const std::string &text, std::size_t font, std::size_t color,
                int x, int baseline, bool centered = false);
  void DrawStatusBar();
  void DrawStartup();
  void DrawMusicControls();
  void DrawVolumeOverlay();
  int MusicButtonAt(int x, int y) const;
  void DragVolume(int y, bool final);
  void UpdateVolumeVisibility();
  bool UpdateClock();
  void DrawLogin();
  void OpenExpression(const std::string &name);
  void ClearExpressionCache();
  ExpressionFrame CacheExpressionFrame(int end_ms, const std::uint8_t *pixels,
                                       const ExpressionBounds &bounds);
  void DrawExpression();
  void PresentStatus();
  void Present();

  Display *display;
  Window window;
  GC graphics_context;
  Pixmap buffer;
  XftDraw *text_draw;
  std::array<XftFont *, 4> fonts;
  std::array<XftColor, 5> colors;
  std::size_t color_count;
  std::filesystem::path asset_directory;
  XImagePtr expression_image;
  // The compressed bytes must outlive the decoder.
  std::vector<std::uint8_t> expression_data;
  AnimationDecoder expression_decoder{nullptr, WebPAnimDecoderDelete};
  std::string active_image;
  std::chrono::steady_clock::time_point expression_started;
  std::vector<ExpressionFrame> expression_frames;
  std::size_t expression_cache_bytes{0};
  std::size_t expression_next_frame{0};
  int expression_frame_end_ms{0};
  bool expression_cache_enabled{true};
  bool expression_cache_complete{false};
  bool expression_first_frame{false};
  ExpressionBounds displayed_expression;
  bool music_mode;
  bool startup_mode;
  std::array<bool, 3> startup_indicators;
  double startup_animation_seconds;
  std::string music_signature;
  xiaocai_msgs::msg::WifiStatus wifi_status;
  xiaocai_msgs::msg::BleStatus ble_status;
  bool login_required;
  bool login_loading;
  std::string login_url;
  std::string login_error;
  std::optional<qrcodegen::QrCode> login_qr;
  std::string clock_text;
  std::function<void(common::MusicAction)> music_control_callback;
  std::function<void(int)> volume_control_callback;
  int pressed_button{-1};
  bool music_paused{false};
  int volume_percent{80};
  int last_sent_volume{-1};
  bool volume_known{false};
  bool dragging_volume{false};
  bool volume_visible{false};
  double volume_visible_until{0.0};
  double last_button_at{-1.0};
  double last_volume_at{-1.0};
};

DisplayWindow::State::~State() {
  ClearExpressionCache();
  expression_image.reset();
  if (display) {
    if (text_draw)
      XftDrawDestroy(text_draw);
    for (auto *font : fonts)
      if (font)
        XftFontClose(display, font);
    const int screen = DefaultScreen(display);
    for (std::size_t index = 0; index < color_count; ++index)
      XftColorFree(display, DefaultVisual(display, screen),
                   DefaultColormap(display, screen), &colors[index]);
    if (buffer)
      XFreePixmap(display, buffer);
    if (graphics_context)
      XFreeGC(display, graphics_context);
    if (window)
      XDestroyWindow(display, window);
    XCloseDisplay(display);
  }
}

int DisplayWindow::State::TextWidth(const std::string &text,
                                    std::size_t font) const {
  XGlyphInfo extent{};
  XftTextExtentsUtf8(display, fonts[font],
                     reinterpret_cast<const FcChar8 *>(text.data()),
                     static_cast<int>(text.size()), &extent);
  return extent.xOff;
}

std::string DisplayWindow::State::FitText(std::string text, std::size_t font,
                                          int width) const {
  if (TextWidth(text, font) <= width)
    return text;
  while (!text.empty()) {
    auto end = text.size() - 1;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80)
      --end;
    text.resize(end);
    if (TextWidth(text + "…", font) <= width)
      break;
  }
  return text + "…";
}

void DisplayWindow::State::DrawText(const std::string &text, std::size_t font,
                                    std::size_t color, int x, int baseline,
                                    bool centered) {
  if (centered)
    x -= TextWidth(text, font) / 2;
  XftDrawStringUtf8(text_draw, &colors[color], fonts[font], x, baseline,
                    reinterpret_cast<const FcChar8 *>(text.data()),
                    static_cast<int>(text.size()));
}

void DisplayWindow::State::DrawStatusBar() {
  const int screen = DefaultScreen(display);
  XSetForeground(display, graphics_context, BlackPixel(display, screen));
  XFillRectangle(display, buffer, graphics_context, 0, 0, 800, 40);
  DrawText(clock_text, 0, 0, 20, 27);

  const std::string speed_text =
      wifi_status.speed_known
          ? "\xE2\x86\x93" + FormatRate(wifi_status.download_bytes_per_second) +
                " \xE2\x86\x91" +
                FormatRate(wifi_status.upload_bytes_per_second)
          : "\xE2\x86\x93-- \xE2\x86\x91--";
  const int speed_x = 712 - TextWidth(speed_text, 0);
  DrawText(speed_text, 0, 2, speed_x, 27);

  XSetLineAttributes(display, graphics_context, 2, LineSolid, CapRound,
                     JoinRound);
  for (int ring = 1; ring <= 3; ++ring) {
    const bool lit = wifi_status.connected && wifi_status.signal_known &&
                     wifi_status.strength > ring;
    XSetForeground(display, graphics_context, colors[lit ? 3 : 1].pixel);
    const int radius = 5 + ring * 5;
    XDrawArc(display, buffer, graphics_context, 744 - radius, 32 - radius,
             radius * 2, radius * 2, 45 * 64, 90 * 64);
  }
  XSetForeground(display, graphics_context,
                 colors[wifi_status.connected ? 3 : 1].pixel);
  XFillArc(display, buffer, graphics_context, 741, 29, 6, 6, 0, 360 * 64);
  if (!wifi_status.connected) {
    XSetForeground(display, graphics_context, colors[2].pixel);
    XDrawLine(display, buffer, graphics_context, 730, 12, 758, 37);
  }

  const bool bluetooth_connected =
      ble_status.state ==
      static_cast<std::uint8_t>(common::BleStatusState::Connected);
  const auto bluetooth_color = colors[bluetooth_connected ? 3 : 1].pixel;
  XSetForeground(display, graphics_context, bluetooth_color);
  XDrawLine(display, buffer, graphics_context, 780, 8, 780, 35);
  XDrawLine(display, buffer, graphics_context, 780, 8, 789, 15);
  XDrawLine(display, buffer, graphics_context, 789, 15, 780, 22);
  XDrawLine(display, buffer, graphics_context, 780, 22, 789, 29);
  XDrawLine(display, buffer, graphics_context, 789, 29, 780, 35);
  XDrawLine(display, buffer, graphics_context, 773, 14, 787, 28);
  XDrawLine(display, buffer, graphics_context, 773, 28, 787, 14);
  if (bluetooth_connected)
    XFillArc(display, buffer, graphics_context, 791, 32, 4, 4, 0, 360 * 64);
  XSetLineAttributes(display, graphics_context, 1, LineSolid, CapButt,
                     JoinMiter);
}

void DisplayWindow::State::DrawStartup() {
  const int screen = DefaultScreen(display);
  XSetForeground(display, graphics_context, BlackPixel(display, screen));
  XFillRectangle(display, buffer, graphics_context, 0, 0, 800, 480);

  const double pulse =
      0.5 + 0.5 * std::sin(startup_animation_seconds * 2.0 * kPi / 3.2);
  const int center_x = 400;
  const int center_y =
      190 + static_cast<int>(std::lround(
                3.0 * std::sin(startup_animation_seconds * 2.0 * kPi / 3.2)));
  XSetLineAttributes(display, graphics_context, 1, LineSolid, CapRound,
                     JoinRound);
  XSetForeground(display, graphics_context, colors[4].pixel);
  const int outer_radius = 77 + static_cast<int>(std::lround(pulse * 5.0));
  XDrawArc(display, buffer, graphics_context, center_x - outer_radius,
           center_y - outer_radius, outer_radius * 2, outer_radius * 2, 0,
           360 * 64);
  XDrawArc(display, buffer, graphics_context, center_x - 58, center_y - 58, 116,
           116, 0, 360 * 64);

  const double blink_phase = std::fmod(startup_animation_seconds, 4.8);
  const int eye_radius_y = blink_phase >= 4.0 && blink_phase < 4.18 ? 2 : 23;
  XSetLineAttributes(display, graphics_context, 6, LineSolid, CapRound,
                     JoinRound);
  XSetForeground(display, graphics_context, colors[3].pixel);
  for (const int eye_x : {center_x - 69, center_x + 69}) {
    XDrawArc(display, buffer, graphics_context, eye_x - 23,
             center_y - eye_radius_y, 46, eye_radius_y * 2, 0, 360 * 64);
  }

  XPoint mouth[]{
      {static_cast<short>(center_x - 20), static_cast<short>(center_y + 22)},
      {static_cast<short>(center_x - 14), static_cast<short>(center_y + 29)},
      {static_cast<short>(center_x - 7), static_cast<short>(center_y + 34)},
      {static_cast<short>(center_x), static_cast<short>(center_y + 36)},
      {static_cast<short>(center_x + 7), static_cast<short>(center_y + 34)},
      {static_cast<short>(center_x + 14), static_cast<short>(center_y + 29)},
      {static_cast<short>(center_x + 20), static_cast<short>(center_y + 22)}};
  XDrawLines(display, buffer, graphics_context, mouth,
             static_cast<int>(sizeof(mouth) / sizeof(mouth[0])),
             CoordModeOrigin);
  XSetLineAttributes(display, graphics_context, 1, LineSolid, CapButt,
                     JoinMiter);

  DrawText("小蔡正在准备中", 1, 0, 400, 302, true);
  DrawText("核心功能准备完成后自动进入待机", 0, 2, 400, 333, true);
  constexpr std::array<const char *, 3> labels{"语音", "识别", "回复"};
  constexpr std::array<int, 3> dot_x{306, 392, 478};
  for (std::size_t index = 0; index < labels.size(); ++index) {
    const auto color = startup_indicators[index] ? 3U : 1U;
    XSetForeground(display, graphics_context, colors[color].pixel);
    XFillArc(display, buffer, graphics_context, dot_x[index] - 4, 369, 8, 8, 0,
             360 * 64);
    DrawText(labels[index], 0, 2, dot_x[index] + 20, 378, true);
  }
}

int DisplayWindow::State::MusicButtonAt(int x, int y) const {
  if (!music_mode || login_required || y < kButtonY ||
      y >= kButtonY + kButtonHeight)
    return -1;
  for (std::size_t i = 0; i < kButtonX.size(); ++i)
    if (x >= kButtonX[i] && x < kButtonX[i] + kButtonWidth)
      return static_cast<int>(i);
  return -1;
}

void DisplayWindow::State::DrawMusicControls() {
  for (std::size_t i = 0; i < kButtonX.size(); ++i) {
    const int x = kButtonX[i];
    const bool pressed = pressed_button == static_cast<int>(i);
    XSetForeground(display, graphics_context, colors[pressed ? 3 : 4].pixel);
    XFillRectangle(display, buffer, graphics_context, x, kButtonY, kButtonWidth,
                   kButtonHeight);
    XSetForeground(display, graphics_context, colors[3].pixel);
    XDrawRectangle(display, buffer, graphics_context, x, kButtonY,
                   kButtonWidth - 1, kButtonHeight - 1);
    const auto foreground = colors[pressed ? 4 : 0].pixel;
    XSetForeground(display, graphics_context, foreground);
    const int center_y = kButtonY + kButtonHeight / 2;
    const int center_x = x + kButtonIconOffset;
    if (i == 1 && !music_paused) {
      XFillRectangle(display, buffer, graphics_context, center_x - 8,
                     center_y - 10, 5, 20);
      XFillRectangle(display, buffer, graphics_context, center_x + 3,
                     center_y - 10, 5, 20);
    } else {
      const int direction = i == 0 ? -1 : 1;
      XPoint triangle[]{{static_cast<short>(center_x + direction * 8),
                         static_cast<short>(center_y)},
                        {static_cast<short>(center_x - direction * 7),
                         static_cast<short>(center_y - 10)},
                        {static_cast<short>(center_x - direction * 7),
                         static_cast<short>(center_y + 10)}};
      XFillPolygon(display, buffer, graphics_context, triangle, 3, Convex,
                   CoordModeOrigin);
      if (i != 1)
        XFillRectangle(display, buffer, graphics_context,
                       center_x + direction * 12 - 1, center_y - 10, 3, 20);
    }
    const auto *label = i == 0         ? "上一首"
                        : i == 2       ? "下一首"
                        : music_paused ? "播放"
                                       : "暂停";
    DrawText(label, 1, pressed ? 4 : 0, x + kButtonLabelOffset, kButtonY + 35,
             true);
  }
  if (volume_visible)
    DrawVolumeOverlay();
}

void DisplayWindow::State::DrawVolumeOverlay() {
  constexpr int panel_left = 724;
  constexpr int panel_top = 128;
  constexpr unsigned int panel_width = 72;
  constexpr unsigned int panel_height = 296;
  XSetForeground(display, graphics_context, colors[4].pixel);
  XFillRectangle(display, buffer, graphics_context, panel_left, panel_top,
                 panel_width, panel_height);
  XSetForeground(display, graphics_context, colors[2].pixel);
  XDrawRectangle(display, buffer, graphics_context, panel_left, panel_top,
                 panel_width - 1, panel_height - 1);
  DrawText("音量", 0, 0, kVolumeX, 154, true);
  DrawText("150", 0, 2, kVolumeX, 181, true);
  XSetForeground(display, graphics_context, colors[2].pixel);
  XFillRectangle(display, buffer, graphics_context, kVolumeX - 3, kVolumeTop, 6,
                 kVolumeBottom - kVolumeTop);
  XSetForeground(display, graphics_context, colors[3].pixel);
  const int thumb = kVolumeBottom -
                    static_cast<int>(std::lround((kVolumeBottom - kVolumeTop) *
                                                 volume_percent / 150.0));
  XFillRectangle(display, buffer, graphics_context, kVolumeX - 3, thumb, 6,
                 kVolumeBottom - thumb);
  XFillArc(display, buffer, graphics_context, kVolumeX - 9, thumb - 9, 18, 18,
           0, 360 * 64);
  DrawText("0", 0, 2, kVolumeX, 372, true);
  DrawText(volume_known ? std::to_string(volume_percent) + "%" : "--%", 0, 3,
           kVolumeX, 402, true);
}

void DisplayWindow::State::DragVolume(int y, bool final) {
  volume_visible = true;
  volume_visible_until = SteadySeconds() + kVolumeVisibleSeconds;
  volume_percent = static_cast<int>(
      std::lround((kVolumeBottom - std::clamp(y, kVolumeTop, kVolumeBottom)) *
                  150.0 / (kVolumeBottom - kVolumeTop)));
  volume_known = true;
  const auto now = SteadySeconds();
  if (volume_control_callback && volume_percent != last_sent_volume &&
      (final || now - last_volume_at >= 0.08)) {
    last_volume_at = now;
    last_sent_volume = volume_percent;
    volume_control_callback(volume_percent);
  }
  DrawMusicControls();
  Present();
}

void DisplayWindow::State::UpdateVolumeVisibility() {
  if (!volume_visible || dragging_volume ||
      SteadySeconds() < volume_visible_until)
    return;
  volume_visible = false;
  DrawMusicControls();
  Present();
}

bool DisplayWindow::State::UpdateClock() {
  const auto updated = LocalClockText();
  if (updated == clock_text)
    return false;
  clock_text = updated;
  return true;
}

void DisplayWindow::State::DrawLogin() {
  if (!login_required)
    return;
  const int screen = DefaultScreen(display);
  XSetForeground(display, graphics_context, BlackPixel(display, screen));
  XFillRectangle(display, buffer, graphics_context, 0, 0, 800, 480);
  DrawText("网易云音乐需要登录", 2, 3, 400, 67, true);
  if (login_qr) {
    constexpr int border = 4;
    const int scale = 288 / (login_qr->getSize() + border * 2);
    const int size = (login_qr->getSize() + border * 2) * scale;
    const int left = (800 - size) / 2;
    const int top = 89 + (288 - size) / 2;
    XSetForeground(display, graphics_context, WhitePixel(display, screen));
    XFillRectangle(display, buffer, graphics_context, left, top, size, size);
    XSetForeground(display, graphics_context, BlackPixel(display, screen));
    for (int y = 0; y < login_qr->getSize(); ++y)
      for (int x = 0; x < login_qr->getSize(); ++x)
        if (login_qr->getModule(x, y))
          XFillRectangle(display, buffer, graphics_context,
                         left + (x + border) * scale,
                         top + (y + border) * scale, scale, scale);
    DrawText("请使用网易云音乐 App 扫码登录", 1, 0, 400, 418, true);
    DrawText("在手机上确认授权后，此页面自动关闭", 0, 2, 400, 451, true);
  } else {
    DrawText(login_loading ? "正在获取登录二维码…" : "暂时无法获取二维码", 2, 0,
             400, 240, true);
    DrawText(login_loading ? "请稍候" : "请检查网络，程序会自动重试", 1, 2, 400,
             285, true);
  }
}

void DisplayWindow::State::ClearExpressionCache() {
  for (const auto &frame : expression_frames)
    if (frame.pixmap)
      XFreePixmap(display, frame.pixmap);
  expression_frames.clear();
  expression_cache_bytes = 0;
}

void DisplayWindow::State::OpenExpression(const std::string &name) {
  expression_first_frame = true;
  displayed_expression = {};
  expression_started = std::chrono::steady_clock::now();
  expression_next_frame = 0;
  expression_frame_end_ms = 0;
  if (expression_cache_complete && active_image == name)
    return;

  ClearExpressionCache();
  expression_decoder.reset();
  expression_cache_enabled = true;
  expression_cache_complete = false;
  active_image = name;
  const auto path = asset_directory / (name + ".webp");
  std::ifstream input(path, std::ios::binary | std::ios::ate);
  const auto size = input.tellg();
  // Check the file and canvas before the decoder allocates frame buffers.
  if (size > 0 && size <= 8 * 1024 * 1024) {
    expression_data.resize(static_cast<std::size_t>(size));
    input.seekg(0);
    if (input.read(reinterpret_cast<char *>(expression_data.data()), size)) {
      const WebPData data{expression_data.data(), expression_data.size()};
      std::unique_ptr<WebPDemuxer, decltype(&WebPDemuxDelete)> demux(
          WebPDemux(&data), WebPDemuxDelete);
      if (demux && WebPDemuxGetI(demux.get(), WEBP_FF_CANVAS_WIDTH) == 800 &&
          WebPDemuxGetI(demux.get(), WEBP_FF_CANVAS_HEIGHT) == 480) {
        WebPAnimDecoderOptions options;
        if (WebPAnimDecoderOptionsInit(&options)) {
          options.color_mode = MODE_bgrA;
          expression_decoder.reset(WebPAnimDecoderNew(&data, &options));
        }
      }
    }
  }
  expression_started = std::chrono::steady_clock::now();
  if (!expression_decoder)
    std::cerr << "Cannot load display expression: " << path << '\n';
}

ExpressionFrame DisplayWindow::State::CacheExpressionFrame(
    int end_ms, const std::uint8_t *pixels, const ExpressionBounds &bounds) {
  ExpressionFrame frame{end_ms, bounds, 0};
  if (!expression_cache_enabled)
    return frame;

  const auto bytes = bounds.Empty() ? 0 : bounds.Width() * bounds.Height() * 4u;
  if (expression_frames.size() >= kMaxCachedFrames ||
      expression_cache_bytes + bytes > kExpressionCacheBytes) {
    ClearExpressionCache();
    expression_cache_enabled = false;
    return frame;
  }

  if (bytes) {
    frame.pixmap = XCreatePixmap(display, buffer, bounds.Width(),
                                 bounds.Height(), expression_image->depth);
    CopyPixels(*expression_image, pixels, bounds);
    XPutImage(display, frame.pixmap, graphics_context, expression_image.get(),
              bounds.left, bounds.top, 0, 0, bounds.Width(), bounds.Height());
  }
  expression_frames.push_back(frame);
  expression_cache_bytes += bytes;
  return frame;
}

void DisplayWindow::State::DrawExpression() {
  auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - expression_started)
                     .count();
  if (elapsed < expression_frame_end_ms)
    return;

  if (expression_decoder && elapsed - expression_frame_end_ms > 500) {
    WebPAnimDecoderReset(expression_decoder.get());
    ClearExpressionCache();
    expression_started += std::chrono::milliseconds(elapsed);
    expression_frame_end_ms = 0;
    elapsed = 0;
  }

  const std::uint8_t *decoded_pixels = nullptr;
  ExpressionFrame frame{};
  while (expression_cache_complete || expression_decoder) {
    if (expression_cache_complete) {
      const auto loop_ms = expression_frames.back().end_ms;
      if (elapsed >= loop_ms) {
        expression_started +=
            std::chrono::milliseconds(elapsed - elapsed % loop_ms);
        elapsed %= loop_ms;
        expression_next_frame = 0;
      }
      while (expression_frames[expression_next_frame].end_ms <= elapsed)
        ++expression_next_frame;
      frame = expression_frames[expression_next_frame++];
      expression_frame_end_ms = frame.end_ms;
      break;
    }

    if (!WebPAnimDecoderHasMoreFrames(expression_decoder.get())) {
      if (expression_cache_enabled && !expression_frames.empty()) {
        expression_cache_complete = true;
        expression_decoder.reset();
        expression_data.clear();
        continue;
      }
      WebPAnimDecoderReset(expression_decoder.get());
      expression_started += std::chrono::milliseconds(expression_frame_end_ms);
      elapsed -= expression_frame_end_ms;
      expression_frame_end_ms = 0;
    }
    std::uint8_t *pixels;
    int end_ms;
    if (!WebPAnimDecoderGetNext(expression_decoder.get(), &pixels, &end_ms) ||
        end_ms <= expression_frame_end_ms) {
      std::cerr << "Cannot decode display expression: " << active_image << '\n';
      expression_decoder.reset();
      ClearExpressionCache();
      frame = {};
      break;
    }
    expression_frame_end_ms = end_ms;
    frame = CacheExpressionFrame(end_ms, pixels, FindExpressionBounds(pixels));
    decoded_pixels = pixels;
    if (elapsed < end_ms)
      break;
  }

  const auto changed = displayed_expression.Union(frame.bounds);
  XSetForeground(display, graphics_context,
                 BlackPixel(display, DefaultScreen(display)));
  if (expression_first_frame) {
    XFillRectangle(display, buffer, graphics_context, 0, kStatusHeight,
                   kDisplayWidth, kDisplayHeight - kStatusHeight);
  } else if (!displayed_expression.Empty()) {
    XFillRectangle(display, buffer, graphics_context, displayed_expression.left,
                   displayed_expression.top, displayed_expression.Width(),
                   displayed_expression.Height());
  }
  displayed_expression = frame.bounds;
  if (!frame.bounds.Empty()) {
    const auto &bounds = frame.bounds;
    if (frame.pixmap) {
      XCopyArea(display, frame.pixmap, buffer, graphics_context, 0, 0,
                bounds.Width(), bounds.Height(), bounds.left, bounds.top);
    } else if (decoded_pixels) {
      CopyPixels(*expression_image, decoded_pixels, bounds);
      XPutImage(display, buffer, graphics_context, expression_image.get(),
                bounds.left, bounds.top, bounds.left, bounds.top,
                bounds.Width(), bounds.Height());
    }
  }
  if (expression_first_frame) {
    expression_first_frame = false;
    Present();
  } else if (!changed.Empty()) {
    XCopyArea(display, buffer, window, graphics_context, changed.left,
              changed.top, changed.Width(), changed.Height(), changed.left,
              changed.top);
    XFlush(display);
  }
}

void DisplayWindow::State::PresentStatus() {
  if (startup_mode || login_required || music_mode || active_image.empty()) {
    Present();
    return;
  }
  DrawStatusBar();
  XCopyArea(display, buffer, window, graphics_context, 0, 0, kDisplayWidth,
            kStatusHeight, 0, 0);
  XFlush(display);
}

void DisplayWindow::State::Present() {
  if (startup_mode)
    DrawStartup();
  DrawLogin();
  DrawStatusBar();
  XCopyArea(display, buffer, window, graphics_context, 0, 0, 800, 480, 0, 0);
  XFlush(display);
}

DisplayWindow::DisplayWindow(std::filesystem::path asset_directory,
                             const std::string &font_family)
    : state_(std::make_unique<State>()) {
  state_->display = XOpenDisplay(nullptr);
  if (!state_->display)
    throw std::runtime_error("Cannot connect to the X11 display");
  const int screen = DefaultScreen(state_->display);
  const int width = DisplayWidth(state_->display, screen);
  const int height = DisplayHeight(state_->display, screen);
  if (width != 800 || height != 480)
    throw std::runtime_error("Expected landscape X11 output 800x480, got " +
                             std::to_string(width) + "x" +
                             std::to_string(height));
  const auto visual = DefaultVisual(state_->display, screen);
  const auto colormap = DefaultColormap(state_->display, screen);
  const auto depth = DefaultDepth(state_->display, screen);
  state_->window = XCreateSimpleWindow(
      state_->display, RootWindow(state_->display, screen), 0, 0, width, height,
      0, BlackPixel(state_->display, screen),
      BlackPixel(state_->display, screen));
  XSetWindowAttributes attributes{};
  attributes.override_redirect = True;
  XChangeWindowAttributes(state_->display, state_->window, CWOverrideRedirect,
                          &attributes);
  XSelectInput(state_->display, state_->window,
               ExposureMask | StructureNotifyMask | ButtonPressMask |
                   ButtonReleaseMask | PointerMotionMask);
  XStoreName(state_->display, state_->window, "Xiaocai Display");
  XGCValues graphics_values{};
  graphics_values.graphics_exposures = False;
  state_->graphics_context = XCreateGC(state_->display, state_->window,
                                       GCGraphicsExposures, &graphics_values);
  state_->buffer =
      XCreatePixmap(state_->display, state_->window, width, height, depth);
  state_->text_draw =
      XftDrawCreate(state_->display, state_->buffer, visual, colormap);
  if (!state_->graphics_context || !state_->buffer || !state_->text_draw)
    throw std::runtime_error("Cannot create display drawing resources");
  const std::array<int, 4> sizes{14, 24, 26, 38};
  for (std::size_t index = 0; index < sizes.size(); ++index) {
    const std::string name =
        font_family + ":pixelsize=" + std::to_string(sizes[index]);
    state_->fonts[index] =
        XftFontOpenName(state_->display, screen, name.c_str());
    if (!state_->fonts[index])
      throw std::runtime_error("Cannot load display font: " + font_family);
  }
  const std::array<XRenderColor, 5> colors{{{0xe3e3, 0xebeb, 0xeeee, 0xffff},
                                            {0x7474, 0x8585, 0x8a8a, 0xffff},
                                            {0x9e9e, 0xacac, 0xb0b0, 0xffff},
                                            {0x2c2c, 0xe6e6, 0xeded, 0xffff},
                                            {0x1616, 0x2828, 0x2b2b, 0xffff}}};
  for (const auto &color : colors) {
    if (!XftColorAllocValue(state_->display, visual, colormap, &color,
                            &state_->colors[state_->color_count]))
      throw std::runtime_error("Cannot allocate display text colors");
    ++state_->color_count;
  }
  state_->asset_directory = std::move(asset_directory);
  state_->expression_image = CreateXImage(state_->display, visual, depth);
  XMapRaised(state_->display, state_->window);
  XFlush(state_->display);
}

DisplayWindow::~DisplayWindow() = default;

void DisplayWindow::ShowImage(const std::string &image_name) {
  if (state_->login_required)
    return;
  if (!state_->music_mode && !state_->startup_mode &&
      state_->active_image == image_name) {
    if (state_->expression_decoder || state_->expression_cache_complete)
      state_->DrawExpression();
    return;
  }
  if (state_->dragging_volume)
    XUngrabPointer(state_->display, CurrentTime);
  state_->dragging_volume = false;
  state_->volume_visible = false;
  state_->pressed_button = -1;
  state_->music_mode = false;
  state_->startup_mode = false;
  state_->music_signature.clear();
  state_->OpenExpression(image_name);
  state_->DrawExpression();
}

void DisplayWindow::ShowStartup(const std::array<bool, 3> &indicators,
                                double animation_seconds) {
  if (state_->dragging_volume)
    XUngrabPointer(state_->display, CurrentTime);
  state_->dragging_volume = false;
  state_->volume_visible = false;
  state_->pressed_button = -1;
  state_->music_mode = false;
  state_->startup_mode = true;
  state_->active_image.clear();
  state_->music_signature.clear();
  state_->startup_indicators = indicators;
  state_->startup_animation_seconds = animation_seconds;
  state_->Present();
}

void DisplayWindow::ShowMusic(const MusicView &view) {
  const int progress =
      view.duration_seconds > 0
          ? static_cast<int>(kMusicWidth * std::clamp(view.position_seconds /
                                                          view.duration_seconds,
                                                      0.0, 1.0))
          : 0;
  auto format_time = [](double value) {
    const int seconds = static_cast<int>(std::clamp(value, 0.0, 359999.0));
    char text[32];
    std::snprintf(text, sizeof(text), "%02d:%02d", seconds / 60, seconds % 60);
    return std::string(text);
  };
  const auto elapsed = format_time(view.position_seconds);
  const auto duration = format_time(view.duration_seconds);
  const std::string signature =
      view.title + '\n' + view.artist + '\n' + view.previous_line + '\n' +
      view.current_line + '\n' + view.next_line + '\n' + elapsed + duration +
      std::to_string(progress) + (view.paused ? "paused" : "playing");
  if (state_->music_mode && state_->music_signature == signature)
    return;
  state_->music_mode = true;
  state_->startup_mode = false;
  state_->music_paused = view.paused;
  state_->music_signature = signature;
  XSetForeground(state_->display, state_->graphics_context,
                 BlackPixel(state_->display, DefaultScreen(state_->display)));
  XFillRectangle(state_->display, state_->buffer, state_->graphics_context, 0,
                 0, 800, 480);
  state_->DrawText(state_->FitText(view.title, 2, kMusicWidth), 2, 0, 32, 72);
  state_->DrawText(state_->FitText(view.artist, 0, kMusicWidth), 0, 2, 32, 98);
  const bool wrap = state_->TextWidth(view.current_line, 3) > kMusicWidth;
  state_->DrawText(state_->FitText(view.previous_line, 1, kMusicWidth), 1, 1,
                   kMusicCenter, wrap ? 154 : 164, true);
  if (wrap) {
    std::size_t split = 0;
    while (split < view.current_line.size()) {
      auto next = split + 1;
      while (next < view.current_line.size() &&
             (static_cast<unsigned char>(view.current_line[next]) & 0xc0) ==
                 0x80)
        ++next;
      if (state_->TextWidth(view.current_line.substr(0, next), 3) > kMusicWidth)
        break;
      split = next;
    }
    state_->DrawText(view.current_line.substr(0, split), 3, 3, kMusicCenter,
                     225, true);
    state_->DrawText(
        state_->FitText(view.current_line.substr(split), 3, kMusicWidth), 3, 3,
        kMusicCenter, 270, true);
  } else {
    const bool placeholder =
        view.current_line == "暂无歌词" || view.current_line == "歌词加载中…";
    state_->DrawText(view.current_line, 3, placeholder ? 2 : 3, kMusicCenter,
                     240, true);
  }
  state_->DrawText(state_->FitText(view.next_line, 1, kMusicWidth), 1, 1,
                   kMusicCenter, wrap ? 318 : 312, true);
  XSetForeground(state_->display, state_->graphics_context,
                 state_->colors[4].pixel);
  XFillRectangle(state_->display, state_->buffer, state_->graphics_context, 32,
                 366, kMusicWidth, 2);
  XSetForeground(state_->display, state_->graphics_context,
                 state_->colors[3].pixel);
  XFillRectangle(state_->display, state_->buffer, state_->graphics_context, 32,
                 366, progress, 2);
  state_->DrawText(elapsed, 0, 2, 32, 392);
  state_->DrawText(view.paused ? "已暂停" : "播放中", 0, 3, kMusicCenter, 392,
                   true);
  state_->DrawText(duration, 0, 2, 768 - state_->TextWidth(duration, 0), 392);
  state_->DrawMusicControls();
  state_->Present();
}

bool DisplayWindow::IsVolumeOverlayActive() const {
  return state_->music_mode && state_->volume_visible;
}

void DisplayWindow::ShowWifiStatus(
    const xiaocai_msgs::msg::WifiStatus &status) {
  const auto &old = state_->wifi_status;
  if (old.available == status.available && old.link_up == status.link_up &&
      old.connected == status.connected &&
      old.ipv4_address == status.ipv4_address &&
      old.signal_known == status.signal_known &&
      old.strength == status.strength &&
      old.speed_known == status.speed_known &&
      old.download_bytes_per_second == status.download_bytes_per_second &&
      old.upload_bytes_per_second == status.upload_bytes_per_second &&
      old.auto_reconnect_enabled == status.auto_reconnect_enabled &&
      old.reconnecting == status.reconnecting &&
      old.reconnect_state == status.reconnect_state)
    return;
  state_->wifi_status = status;
  state_->PresentStatus();
}

void DisplayWindow::ShowBleStatus(const xiaocai_msgs::msg::BleStatus &status) {
  const auto &old = state_->ble_status;
  if (old.state == status.state &&
      old.connected_address == status.connected_address &&
      old.connected_name == status.connected_name)
    return;
  state_->ble_status = status;
  state_->PresentStatus();
}

void DisplayWindow::RefreshClock() {
  if (state_->UpdateClock())
    state_->PresentStatus();
}

void DisplayWindow::SetMusicControlCallback(
    std::function<void(common::MusicAction)> callback) {
  state_->music_control_callback = std::move(callback);
}

void DisplayWindow::SetVolumeControlCallback(
    std::function<void(int)> callback) {
  state_->volume_control_callback = std::move(callback);
}

void DisplayWindow::ShowVolume(int percent) {
  if (percent < 0 || percent > 150 || state_->dragging_volume ||
      (state_->volume_known && state_->volume_percent == percent))
    return;
  state_->volume_known = true;
  state_->volume_percent = percent;
  if (state_->music_mode && !state_->login_required) {
    state_->DrawMusicControls();
    state_->Present();
  }
}

void DisplayWindow::ShowLogin(bool required, bool loading,
                              const std::string &url,
                              const std::string &error) {
  if (state_->login_required == required && state_->login_loading == loading &&
      state_->login_url == url && state_->login_error == error)
    return;
  state_->login_required = required;
  if (required) {
    if (state_->dragging_volume)
      XUngrabPointer(state_->display, CurrentTime);
    state_->dragging_volume = false;
    state_->volume_visible = false;
    state_->pressed_button = -1;
  }
  state_->login_loading = loading;
  state_->login_error = error;
  if (state_->login_url != url) {
    state_->login_url = url;
    state_->login_qr.reset();
    if (url.rfind("https://163cn.tv/", 0) == 0 && url.size() <= 512)
      state_->login_qr = qrcodegen::QrCode::encodeText(
          url.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
  }
  // The login page owns the whole backing buffer. Invalidate the normal page
  // cache so closing it restores the current face or lyrics on the next
  // refresh.
  state_->active_image.clear();
  state_->music_signature.clear();
  state_->Present();
}

void DisplayWindow::ProcessEvents() {
  XEvent event{};
  while (XPending(state_->display) > 0) {
    XNextEvent(state_->display, &event);
    if (event.type == Expose && event.xexpose.count == 0)
      state_->Present();
    if (!state_->music_mode || state_->login_required)
      continue;
    if (event.type == ButtonPress && event.xbutton.button == Button1) {
      const int x = event.xbutton.x;
      const int y = event.xbutton.y;
      if (x >= kVolumePanelLeft && y >= kVolumeGestureTop &&
          y <= kVolumeGestureBottom) {
        state_->dragging_volume = true;
        XGrabPointer(state_->display, state_->window, False,
                     PointerMotionMask | ButtonReleaseMask, GrabModeAsync,
                     GrabModeAsync, None, None, CurrentTime);
        state_->DragVolume(y, false);
      } else {
        state_->pressed_button = state_->MusicButtonAt(x, y);
        state_->DrawMusicControls();
        state_->Present();
      }
    } else if (event.type == MotionNotify && state_->dragging_volume) {
      state_->DragVolume(event.xmotion.y, false);
    } else if (event.type == ButtonRelease && event.xbutton.button == Button1) {
      if (state_->dragging_volume) {
        state_->DragVolume(event.xbutton.y, true);
        state_->dragging_volume = false;
        XUngrabPointer(state_->display, CurrentTime);
      } else {
        const auto button = state_->pressed_button;
        state_->pressed_button = -1;
        state_->DrawMusicControls();
        state_->Present();
        const auto now = SteadySeconds();
        if (button >= 0 &&
            button == state_->MusicButtonAt(event.xbutton.x, event.xbutton.y) &&
            now - state_->last_button_at >= 0.6 &&
            state_->music_control_callback) {
          state_->last_button_at = now;
          const auto action = button == 0   ? common::MusicAction::Previous
                              : button == 2 ? common::MusicAction::Next
                              : state_->music_paused
                                  ? common::MusicAction::Resume
                                  : common::MusicAction::Pause;
          state_->music_control_callback(action);
        }
      }
    }
  }
  state_->UpdateVolumeVisibility();
}

} // namespace xiaocai_robot
