// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "chainwatcher/render/canvas.hpp"

namespace chainwatcher {

class SvgCanvas final : public ICanvas {
public:
  SvgCanvas(int width, int height);
  [[nodiscard]] int width() const override {
    return width_;
  }
  [[nodiscard]] int height() const override {
    return height_;
  }
  void fill_rect(Rect rectangle, Color color) override;
  void stroke_rect(Rect rectangle, Color color, int thickness) override;
  void line(int x1, int y1, int x2, int y2, Color color, int thickness) override;
  [[nodiscard]] TextSize measure_text(std::string_view text, int pixel_size) const override;
  void draw_text(int x, int baseline_y, std::string_view text, int pixel_size,
                 Color color) override;
  void push_clip(Rect rectangle) override;
  void pop_clip() override;
  [[nodiscard]] std::string finish() const;

private:
  [[nodiscard]] std::string clip_attribute() const;

  int width_;
  int height_;
  std::vector<std::string> definitions_;
  std::vector<std::string> elements_;
  std::vector<std::string> clip_ids_;
  std::size_t next_clip_id_{0};
};

} // namespace chainwatcher
