// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string_view>

namespace chainwatcher {

struct Color {
  std::uint8_t red{0};
  std::uint8_t green{0};
  std::uint8_t blue{0};
};

struct Rect {
  int x{0};
  int y{0};
  int width{0};
  int height{0};
};

struct TextSize {
  int width{0};
  int height{0};
};

class ICanvas {
public:
  [[nodiscard]] virtual int width() const = 0;
  [[nodiscard]] virtual int height() const = 0;
  virtual void fill_rect(Rect rectangle, Color color) = 0;
  virtual void stroke_rect(Rect rectangle, Color color, int thickness) = 0;
  virtual void line(int x1, int y1, int x2, int y2, Color color, int thickness) = 0;
  [[nodiscard]] virtual TextSize measure_text(std::string_view text, int pixel_size) const = 0;
  virtual void draw_text(int x, int baseline_y, std::string_view text, int pixel_size,
                         Color color) = 0;
  virtual void push_clip(Rect rectangle) = 0;
  virtual void pop_clip() = 0;
  virtual ~ICanvas() = default;
};

} // namespace chainwatcher
