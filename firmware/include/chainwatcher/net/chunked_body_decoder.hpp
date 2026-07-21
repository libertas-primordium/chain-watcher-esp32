// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace chainwatcher::net {

inline constexpr std::size_t kMaximumChunkMetadataLineStorage = 256U;

struct ChunkedBodyLimits {
  std::size_t maximum_decoded_body_bytes{std::size_t{128U} * 1024U};
  std::size_t maximum_chunk_bytes{std::size_t{128U} * 1024U};
  std::size_t maximum_chunk_count{2'048U};
  std::size_t maximum_metadata_bytes{std::size_t{32U} * 1024U};
  std::size_t maximum_trailer_bytes{1'024U};
  std::size_t maximum_trailer_count{16U};
  std::size_t maximum_line_bytes{192U};
};

enum class ChunkedBodyStatus : std::uint8_t {
  Reading,
  Complete,
  InvalidLimits,
  Malformed,
  Truncated,
  ChunkTooLarge,
  BodyTooLarge,
  TooManyChunks,
  MetadataTooLarge,
  TrailerTooLarge,
  TooManyTrailers,
  LineTooLong,
};

struct ChunkedByteResult {
  ChunkedBodyStatus status{ChunkedBodyStatus::Reading};
  bool has_decoded_byte{false};
  char decoded_byte{'\0'};
};

// Incremental RFC 9112 chunked framing decoder. Chunk metadata and trailers
// are consumed internally and are never exposed as JSON bytes.
class BoundedChunkedBodyDecoder {
public:
  explicit BoundedChunkedBodyDecoder(ChunkedBodyLimits limits = {});

  [[nodiscard]] ChunkedByteResult push(char byte);
  [[nodiscard]] ChunkedBodyStatus finish();
  [[nodiscard]] ChunkedBodyStatus status() const {
    return status_;
  }
  [[nodiscard]] std::size_t decoded_bytes() const {
    return decoded_bytes_;
  }

private:
  enum class State : std::uint8_t {
    SizeLine,
    ChunkData,
    ChunkDataCr,
    ChunkDataLf,
    TrailerLine,
    Complete,
    Failed,
  };

  [[nodiscard]] ChunkedBodyStatus fail(ChunkedBodyStatus status);
  [[nodiscard]] ChunkedBodyStatus process_size_line();
  [[nodiscard]] ChunkedBodyStatus process_trailer_line();
  [[nodiscard]] ChunkedByteResult push_metadata_byte(char byte);

  ChunkedBodyLimits limits_{};
  std::array<char, kMaximumChunkMetadataLineStorage> line_{};
  std::size_t line_size_{0U};
  std::size_t chunk_remaining_{0U};
  std::size_t decoded_bytes_{0U};
  std::size_t chunk_count_{0U};
  std::size_t metadata_bytes_{0U};
  std::size_t trailer_bytes_{0U};
  std::size_t trailer_count_{0U};
  bool pending_carriage_return_{false};
  State state_{State::SizeLine};
  ChunkedBodyStatus status_{ChunkedBodyStatus::Reading};
};

} // namespace chainwatcher::net
