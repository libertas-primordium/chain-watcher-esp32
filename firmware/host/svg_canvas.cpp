// SPDX-License-Identifier: Apache-2.0
#include "svg_canvas.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>

namespace chainwatcher {
namespace {

[[nodiscard]] std::string color_hex(const Color color) {
  std::ostringstream output;
  output << '#' << std::hex << std::setfill('0') << std::setw(2) << static_cast<unsigned>(color.red)
         << std::setw(2) << static_cast<unsigned>(color.green) << std::setw(2)
         << static_cast<unsigned>(color.blue);
  return output.str();
}

[[nodiscard]] std::string escape_xml(const std::string_view input) {
  std::string output;
  output.reserve(input.size());
  for (const char character : input) {
    switch (character) {
    case '&':
      output += "&amp;";
      break;
    case '<':
      output += "&lt;";
      break;
    case '>':
      output += "&gt;";
      break;
    case '"':
      output += "&quot;";
      break;
    default:
      output.push_back(character);
    }
  }
  return output;
}

} // namespace

SvgCanvas::SvgCanvas(const int width, const int height) : width_(width), height_(height) {}

std::string SvgCanvas::clip_attribute() const {
  return clip_ids_.empty() ? std::string{} : " clip-path=\"url(#" + clip_ids_.back() + ")\"";
}

void SvgCanvas::fill_rect(const Rect rectangle, const Color color) {
  elements_.push_back("<rect x=\"" + std::to_string(rectangle.x) + "\" y=\"" +
                      std::to_string(rectangle.y) + "\" width=\"" +
                      std::to_string(std::max(0, rectangle.width)) + "\" height=\"" +
                      std::to_string(std::max(0, rectangle.height)) + "\" fill=\"" +
                      color_hex(color) + "\"" + clip_attribute() + "/>");
}

void SvgCanvas::stroke_rect(const Rect rectangle, const Color color, const int thickness) {
  elements_.push_back("<rect x=\"" + std::to_string(rectangle.x) + "\" y=\"" +
                      std::to_string(rectangle.y) + "\" width=\"" +
                      std::to_string(std::max(0, rectangle.width)) + "\" height=\"" +
                      std::to_string(std::max(0, rectangle.height)) + "\" fill=\"none\" stroke=\"" +
                      color_hex(color) + "\" stroke-width=\"" + std::to_string(thickness) + "\"" +
                      clip_attribute() + "/>");
}

void SvgCanvas::line(const int x1, const int y1, const int x2, const int y2, const Color color,
                     const int thickness) {
  elements_.push_back("<line x1=\"" + std::to_string(x1) + "\" y1=\"" + std::to_string(y1) +
                      "\" x2=\"" + std::to_string(x2) + "\" y2=\"" + std::to_string(y2) +
                      "\" stroke=\"" + color_hex(color) + "\" stroke-width=\"" +
                      std::to_string(thickness) + "\"" + clip_attribute() + "/>");
}

TextSize SvgCanvas::measure_text(const std::string_view text, const int pixel_size) const {
  // A deterministic monospace approximation keeps snapshots independent of host fonts.
  return TextSize{static_cast<int>(text.size()) * pixel_size * 3 / 5, pixel_size};
}

void SvgCanvas::draw_text(const int x, const int baseline_y, const std::string_view text,
                          const int pixel_size, const Color color) {
  elements_.push_back("<text x=\"" + std::to_string(x) + "\" y=\"" + std::to_string(baseline_y) +
                      "\" font-family=\"ui-monospace,monospace\" font-size=\"" +
                      std::to_string(pixel_size) + "\" fill=\"" + color_hex(color) + "\"" +
                      clip_attribute() + ">" + escape_xml(text) + "</text>");
}

void SvgCanvas::push_clip(const Rect rectangle) {
  const std::string id = "clip" + std::to_string(next_clip_id_++);
  definitions_.push_back("<clipPath id=\"" + id + "\"><rect x=\"" + std::to_string(rectangle.x) +
                         "\" y=\"" + std::to_string(rectangle.y) + "\" width=\"" +
                         std::to_string(std::max(0, rectangle.width)) + "\" height=\"" +
                         std::to_string(std::max(0, rectangle.height)) + "\"/></clipPath>");
  clip_ids_.push_back(id);
}

void SvgCanvas::pop_clip() {
  if (!clip_ids_.empty()) {
    clip_ids_.pop_back();
  }
}

std::string SvgCanvas::finish() const {
  std::ostringstream output;
  output << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
         << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << width_ << "\" height=\""
         << height_ << "\" viewBox=\"0 0 " << width_ << ' ' << height_
         << "\" role=\"img\" aria-label=\"Chain Watcher ESP32 prototype\">\n";
  if (!definitions_.empty()) {
    output << "<defs>\n";
    for (const auto& definition : definitions_) {
      output << definition << '\n';
    }
    output << "</defs>\n";
  }
  for (const auto& element : elements_) {
    output << element << '\n';
  }
  output << "</svg>\n";
  return output.str();
}

} // namespace chainwatcher
