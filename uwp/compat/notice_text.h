#pragma once
// Port-owned: text of the in-game notices, with "{View}" drawn as the View button. (D-46)

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

// A disc with the two overlapping windows of the View button.
inline void g64_uwp_draw_view_button(SDL_Surface *surface, float left, float top,
                                     float size) {
  const float r = size * 0.5f, cx = left + r, cy = top + r;
  const float half_w = r * 0.36f, half_h = r * 0.30f, shift = r * 0.17f;
  const float line = std::max(1.0f, size * 0.07f);
  const auto window = [&](float x, float y, float at) {
    const float dx = std::fabs(x - cx - at), dy = std::fabs(y - cy - at);
    if (dx > half_w || dy > half_h)
      return 0; // outside
    return dx > half_w - line || dy > half_h - line ? 2 : 1; // frame, inside
  };
  constexpr int kSamples = 4;
  for (int y = std::max(0, int(top)); y < std::min(surface->h, int(top + size) + 1); ++y) {
    uint32_t *row = reinterpret_cast<uint32_t *>(
        static_cast<uint8_t *>(surface->pixels) + y * surface->pitch);
    for (int x = std::max(0, int(left)); x < std::min(surface->w, int(left + size) + 1); ++x) {
      int covered = 0, white = 0;
      for (int s = 0; s < kSamples * kSamples; ++s) {
        const float px = x + (s % kSamples + 0.5f) / kSamples;
        const float py = y + (s / kSamples + 0.5f) / kSamples;
        const float d = std::hypot(px - cx, py - cy);
        if (d > r)
          continue;
        ++covered;
        const int front = window(px, py, shift);
        const int part = front ? front : window(px, py, -shift);
        white += part == 2 || d > r - line;
      }
      if (!covered)
        continue;
      const auto mix = [&](int body) {
        return uint32_t((body * (covered - white) + 255 * white) / covered);
      };
      row[x] = uint32_t(covered * 255 / (kSamples * kSamples)) << 24 |
               mix(70) << 16 | mix(82) << 8 | mix(110);
    }
  }
}

// Like TTF_RenderText_Blended_Wrapped, one paragraph at a time.
inline SDL_Surface *g64_uwp_render_notice(TTF_Font *font, const std::string &message,
                                          SDL_Color color, int wrap) {
  static const std::string kView = "{View}";
  if (message.find(kView) == std::string::npos)
    return TTF_RenderText_Blended_Wrapped(font, message.c_str(), 0, color, wrap);
  std::vector<SDL_Surface *> lines;
  int width = 1, height = 0;
  const int size = TTF_GetFontHeight(font);
  for (size_t start = 0; start <= message.size();) {
    const size_t end = std::min(message.find('\n', start), message.size());
    std::string line = message.substr(start, end - start);
    start = end + 1;
    const size_t at = line.find(kView);
    int left = 0, room = 0;
    if (at != std::string::npos) {
      // Spaces keep room for the button.
      int space = 0;
      TTF_GetStringSize(font, " ", 1, &space, nullptr);
      const std::string gap(size_t(size / std::max(1, space) + 1), ' ');
      TTF_GetStringSize(font, line.c_str(), at, &left, nullptr);
      room = int(gap.size()) * space;
      line.replace(at, kView.size(), gap);
    }
    SDL_Surface *text = TTF_RenderText_Blended_Wrapped(
        font, line.empty() ? " " : line.c_str(), 0, color, wrap);
    if (!text)
      continue;
    if (at != std::string::npos)
      g64_uwp_draw_view_button(text, left + (room - size * 0.92f) * 0.5f, size * 0.04f,
                               size * 0.92f);
    width = std::max(width, text->w);
    height += text->h;
    lines.push_back(text);
  }
  SDL_Surface *all = lines.empty() ? nullptr : SDL_CreateSurface(width, height, SDL_PIXELFORMAT_ARGB8888);
  int y = 0;
  for (SDL_Surface *text : lines) {
    SDL_Rect to = {0, y, text->w, text->h};
    SDL_SetSurfaceBlendMode(text, SDL_BLENDMODE_NONE);
    if (all)
      SDL_BlitSurface(text, nullptr, all, &to);
    y += text->h;
    SDL_DestroySurface(text);
  }
  return all;
}
