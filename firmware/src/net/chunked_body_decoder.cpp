// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/net/chunked_body_decoder.hpp"

#include <cctype>
#include <limits>
#include <string_view>

namespace chainwatcher::net {
namespace {

int hex_digit(const char byte) {
  if (byte >= '0' && byte <= '9')
    return byte - '0';
  if (byte >= 'a' && byte <= 'f')
    return byte - 'a' + 10;
  if (byte >= 'A' && byte <= 'F')
    return byte - 'A' + 10;
  return -1;
}

bool valid_header_name(const std::string_view name) {
  if (name.empty())
    return false;
  for (const char byte : name) {
    const unsigned char value = static_cast<unsigned char>(byte);
    if (std::isalnum(value) == 0 && byte != '!' && byte != '#' && byte != '$' && byte != '%' &&
        byte != '&' && byte != '\'' && byte != '*' && byte != '+' && byte != '-' && byte != '.' &&
        byte != '^' && byte != '_' && byte != '`' && byte != '|' && byte != '~') {
      return false;
    }
  }
  return true;
}

bool equal_case_insensitive(const std::string_view lhs, const std::string_view rhs) {
  if (lhs.size() != rhs.size())
    return false;
  for (std::size_t index = 0U; index < lhs.size(); ++index) {
    if (std::tolower(static_cast<unsigned char>(lhs[index])) !=
        std::tolower(static_cast<unsigned char>(rhs[index]))) {
      return false;
    }
  }
  return true;
}

} // namespace

BoundedChunkedBodyDecoder::BoundedChunkedBodyDecoder(const ChunkedBodyLimits limits)
    : limits_(limits) {
  if (limits_.maximum_decoded_body_bytes == 0U || limits_.maximum_chunk_bytes == 0U ||
      limits_.maximum_chunk_count == 0U || limits_.maximum_metadata_bytes == 0U ||
      limits_.maximum_trailer_bytes == 0U || limits_.maximum_trailer_count == 0U ||
      limits_.maximum_line_bytes == 0U || limits_.maximum_line_bytes >= line_.size()) {
    status_ = ChunkedBodyStatus::InvalidLimits;
    state_ = State::Failed;
  }
}

ChunkedBodyStatus BoundedChunkedBodyDecoder::fail(const ChunkedBodyStatus status) {
  status_ = status;
  state_ = State::Failed;
  return status_;
}

ChunkedBodyStatus BoundedChunkedBodyDecoder::process_size_line() {
  const std::string_view line(line_.data(), line_size_);
  const std::size_t extension = line.find(';');
  const std::string_view size_text = line.substr(0U, extension);
  if (size_text.empty())
    return fail(ChunkedBodyStatus::Malformed);
  std::size_t chunk_size = 0U;
  for (const char byte : size_text) {
    const int digit = hex_digit(byte);
    if (digit < 0)
      return fail(ChunkedBodyStatus::Malformed);
    const std::size_t converted = static_cast<std::size_t>(digit);
    if (chunk_size > (std::numeric_limits<std::size_t>::max() - converted) / 16U) {
      return fail(ChunkedBodyStatus::ChunkTooLarge);
    }
    chunk_size = chunk_size * 16U + converted;
    if (chunk_size > limits_.maximum_chunk_bytes) {
      return fail(ChunkedBodyStatus::ChunkTooLarge);
    }
  }
  if (extension != std::string_view::npos && extension + 1U == line.size()) {
    return fail(ChunkedBodyStatus::Malformed);
  }
  if (chunk_size == 0U) {
    state_ = State::TrailerLine;
    return status_;
  }
  ++chunk_count_;
  if (chunk_count_ > limits_.maximum_chunk_count) {
    return fail(ChunkedBodyStatus::TooManyChunks);
  }
  if (chunk_size > limits_.maximum_decoded_body_bytes ||
      decoded_bytes_ > limits_.maximum_decoded_body_bytes - chunk_size) {
    return fail(ChunkedBodyStatus::BodyTooLarge);
  }
  chunk_remaining_ = chunk_size;
  state_ = State::ChunkData;
  return status_;
}

ChunkedBodyStatus BoundedChunkedBodyDecoder::process_trailer_line() {
  const std::string_view line(line_.data(), line_size_);
  if (line.empty()) {
    status_ = ChunkedBodyStatus::Complete;
    state_ = State::Complete;
    return status_;
  }
  if (line.front() == ' ' || line.front() == '\t') {
    return fail(ChunkedBodyStatus::Malformed);
  }
  ++trailer_count_;
  if (trailer_count_ > limits_.maximum_trailer_count) {
    return fail(ChunkedBodyStatus::TooManyTrailers);
  }
  const std::size_t colon = line.find(':');
  if (colon == std::string_view::npos || !valid_header_name(line.substr(0U, colon))) {
    return fail(ChunkedBodyStatus::Malformed);
  }
  const std::string_view name = line.substr(0U, colon);
  if (equal_case_insensitive(name, "Content-Length") ||
      equal_case_insensitive(name, "Transfer-Encoding")) {
    return fail(ChunkedBodyStatus::Malformed);
  }
  return status_;
}

ChunkedByteResult BoundedChunkedBodyDecoder::push_metadata_byte(const char byte) {
  ++metadata_bytes_;
  if (metadata_bytes_ > limits_.maximum_metadata_bytes) {
    return {fail(ChunkedBodyStatus::MetadataTooLarge), false, '\0'};
  }
  if (state_ == State::TrailerLine) {
    ++trailer_bytes_;
    if (trailer_bytes_ > limits_.maximum_trailer_bytes) {
      return {fail(ChunkedBodyStatus::TrailerTooLarge), false, '\0'};
    }
  }
  if (pending_carriage_return_) {
    if (byte != '\n') {
      return {fail(ChunkedBodyStatus::Malformed), false, '\0'};
    }
    pending_carriage_return_ = false;
    const ChunkedBodyStatus processed =
        state_ == State::SizeLine ? process_size_line() : process_trailer_line();
    line_size_ = 0U;
    return {processed, false, '\0'};
  }
  if (byte == '\r') {
    pending_carriage_return_ = true;
    return {status_, false, '\0'};
  }
  if (byte == '\n') {
    return {fail(ChunkedBodyStatus::Malformed), false, '\0'};
  }
  const unsigned char value = static_cast<unsigned char>(byte);
  if ((value < 0x20U && byte != '\t') || value == 0x7fU) {
    return {fail(ChunkedBodyStatus::Malformed), false, '\0'};
  }
  if (line_size_ >= limits_.maximum_line_bytes || line_size_ + 1U >= line_.size()) {
    return {fail(ChunkedBodyStatus::LineTooLong), false, '\0'};
  }
  line_[line_size_++] = byte;
  return {status_, false, '\0'};
}

ChunkedByteResult BoundedChunkedBodyDecoder::push(const char byte) {
  if (status_ != ChunkedBodyStatus::Reading) {
    return {status_, false, '\0'};
  }
  switch (state_) {
  case State::SizeLine:
  case State::TrailerLine:
    return push_metadata_byte(byte);
  case State::ChunkData:
    ++decoded_bytes_;
    --chunk_remaining_;
    if (chunk_remaining_ == 0U)
      state_ = State::ChunkDataCr;
    return {status_, true, byte};
  case State::ChunkDataCr:
    if (byte != '\r') {
      return {fail(ChunkedBodyStatus::Malformed), false, '\0'};
    }
    ++metadata_bytes_;
    if (metadata_bytes_ > limits_.maximum_metadata_bytes) {
      return {fail(ChunkedBodyStatus::MetadataTooLarge), false, '\0'};
    }
    state_ = State::ChunkDataLf;
    return {status_, false, '\0'};
  case State::ChunkDataLf:
    if (byte != '\n') {
      return {fail(ChunkedBodyStatus::Malformed), false, '\0'};
    }
    ++metadata_bytes_;
    if (metadata_bytes_ > limits_.maximum_metadata_bytes) {
      return {fail(ChunkedBodyStatus::MetadataTooLarge), false, '\0'};
    }
    state_ = State::SizeLine;
    return {status_, false, '\0'};
  case State::Complete:
    return {ChunkedBodyStatus::Complete, false, '\0'};
  case State::Failed:
    return {status_, false, '\0'};
  }
  return {fail(ChunkedBodyStatus::Malformed), false, '\0'};
}

ChunkedBodyStatus BoundedChunkedBodyDecoder::finish() {
  if (status_ != ChunkedBodyStatus::Reading)
    return status_;
  return fail(ChunkedBodyStatus::Truncated);
}

} // namespace chainwatcher::net
