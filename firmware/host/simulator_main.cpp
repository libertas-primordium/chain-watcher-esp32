// SPDX-License-Identifier: Apache-2.0
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>

#include "chainwatcher/model/types.hpp"
#include "chainwatcher/origin/policy.hpp"
#include "chainwatcher/render/renderer.hpp"
#include "chainwatcher/sources/deferred.hpp"
#include "chainwatcher/sources/mempool_api.hpp"
#include "svg_canvas.hpp"

namespace {

using namespace chainwatcher;

struct Options {
  std::string fixture;
  std::string kind{"mempool"};
  std::string layout{"landscape"};
  std::string output;
  int width{0};
  int height{0};
};

[[nodiscard]] bool parse_int(const char* input, int& output) {
  char* end = nullptr;
  const long value = std::strtol(input, &end, 10);
  if (end == input || *end != '\0' || value < 120 || value > 4'096) {
    return false;
  }
  output = static_cast<int>(value);
  return true;
}

[[nodiscard]] bool parse_options(const int argc, char** argv, Options& options) {
  for (int index = 1; index < argc; ++index) {
    const std::string_view argument = argv[index];
    if (argument == "--help") {
      std::cout << "Usage: chain-watcher-sim [--fixture PATH] [--kind "
                   "mempool|rpc|stratum|error|stale|celebration] "
                   "[--layout landscape|portrait] [--width PX] [--height PX] --output PATH\n";
      return false;
    }
    if (index + 1 >= argc) {
      std::cerr << "missing value for " << argument << '\n';
      return false;
    }
    const char* value = argv[++index];
    if (argument == "--fixture") {
      options.fixture = value;
    } else if (argument == "--kind") {
      options.kind = value;
    } else if (argument == "--layout") {
      options.layout = value;
    } else if (argument == "--width") {
      if (!parse_int(value, options.width))
        return false;
    } else if (argument == "--height") {
      if (!parse_int(value, options.height))
        return false;
    } else if (argument == "--output") {
      options.output = value;
    } else {
      std::cerr << "unknown option: " << argument << '\n';
      return false;
    }
  }
  if (options.output.empty() || (options.layout != "landscape" && options.layout != "portrait")) {
    return false;
  }
  if (options.kind != "mempool" && options.kind != "rpc" && options.kind != "stratum" &&
      options.kind != "error" && options.kind != "stale" && options.kind != "celebration") {
    std::cerr << "unsupported fixture kind: " << options.kind << '\n';
    return false;
  }
  if (options.width == 0)
    options.width = options.layout == "portrait" ? 240 : 320;
  if (options.height == 0)
    options.height = options.layout == "portrait" ? 320 : 240;
  return true;
}

[[nodiscard]] ConfirmedBlock synthetic_confirmed() {
  ConfirmedBlock block;
  const auto hash =
      BlockHash::parse("00000000000000000001923456789abcdef00112233445566778899aabbccddee");
  const auto parent =
      BlockHash::parse("0000000000000000000276543210abcdef00112233445566778899aabbccdd11");
  block.hash = hash.value();
  block.parent_hash = parent.value();
  block.height = BlockHeight{906'421U};
  block.timestamp = UnixSeconds{1'752'400'000U};
  block.transaction_count = TransactionCount{3'107U};
  block.size_bytes = 1'613'200U;
  block.weight = WeightUnits{3'976'000U};
  block.total_fees = Satoshis{21'500'000U};
  block.median_fee_rate = FeeRate{8'400U};
  block.valid = true;
  block.freshness = Freshness::Fresh;
  block.capabilities.add(Capability::Hash);
  block.capabilities.add(Capability::Height);
  block.capabilities.add(Capability::Timestamp);
  block.capabilities.add(Capability::TransactionCount);
  block.capabilities.add(Capability::Weight);
  block.capabilities.add(Capability::TotalFees);
  block.capabilities.add(Capability::MedianFeeRate);
  block.raster.kind = RasterKind::ConfirmedFill;
  for (std::size_t index = 0; index < 95U; ++index) {
    block.raster.cells[index] = static_cast<std::uint8_t>(1U + index % kFeeBandCount);
  }
  (void)block.pool_name.set("Example Pool");
  (void)block.pool_slug.set("example-pool");
  block.capabilities.add(Capability::PoolAttribution);
  return block;
}

[[nodiscard]] BlockClockState synthetic_state(const std::string& kind) {
  BlockClockState state;
  state.sequence = 42U;
  state.confirmed = synthetic_confirmed();
  const CandidateKind candidate_kind =
      kind == "rpc"
          ? CandidateKind::RpcTemplate
          : (kind == "stratum" ? CandidateKind::StratumJob : CandidateKind::MempoolProjection);
  DemoWorkSource source(candidate_kind);
  state.candidate = source.fetch_candidate(&state.confirmed).value();
  if (candidate_kind == CandidateKind::MempoolProjection) {
    (void)state.candidate.source_identity.set("mempool.space");
  }
  state.sources.work = SourceHealth::Healthy;
  state.sources.chain = SourceHealth::Healthy;
  state.connection.stage = ConnectionStage::Ready;
  state.connection.wifi_connected = true;
  if (kind == "stale" || kind == "error") {
    state.candidate.freshness = Freshness::Stale;
    state.confirmed.freshness = Freshness::Stale;
    state.sources.work = kind == "error" ? SourceHealth::Failed : SourceHealth::Stale;
    state.sources.chain = SourceHealth::Stale;
    (void)state.connection.error_category.set(kind == "error" ? "TLS validation failed"
                                                              : "source data stale");
  }
  if (kind == "celebration") {
    MempoolPoolAttributionDetector detector("example-pool");
    state.origin = detector.evaluate(state.confirmed);
  }
  return state;
}

[[nodiscard]] Result<BlockClockState> fixture_state(const std::string& path) {
  std::string resolved_path = path;
  if (path == "mempool" || path == "combined-valid") {
    resolved_path = "fixtures/mempool-api/combined_valid.json";
  }
  std::ifstream input(resolved_path, std::ios::binary);
  if (!input) {
    return Result<BlockClockState>::failure(
        Error::make(ErrorCode::InvalidArgument, "simulator", "fixture cannot be opened"));
  }
  const std::string payload((std::istreambuf_iterator<char>(input)),
                            std::istreambuf_iterator<char>());
  const auto parsed = parse_combined_mempool_fixture(payload, "synthetic fixture");
  if (!parsed) {
    return Result<BlockClockState>::failure(parsed.error());
  }
  BlockClockState state;
  state.sequence = 1U;
  state.candidate = parsed.value().first;
  state.confirmed = parsed.value().second;
  state.sources.work = SourceHealth::Healthy;
  state.sources.chain = SourceHealth::Healthy;
  state.connection.stage = ConnectionStage::Ready;
  state.connection.wifi_connected = true;
  return Result<BlockClockState>::success(state);
}

} // namespace

int main(const int argc, char** argv) {
  Options options;
  if (!parse_options(argc, argv, options)) {
    return argc > 1 && std::string_view(argv[1]) == "--help" ? 0 : 2;
  }
  BlockClockState state;
  if (!options.fixture.empty()) {
    const auto loaded = fixture_state(options.fixture);
    if (!loaded) {
      std::cerr << loaded.error().stage << ": " << loaded.error().message << '\n';
      return 3;
    }
    state = loaded.value();
  } else {
    state = synthetic_state(options.kind);
  }

  SvgCanvas canvas(options.width, options.height);
  BlockClockRenderer renderer;
  AnimationController animation;
  if (options.kind == "celebration") {
    animation.request_new_block(state.confirmed.hash, BlockOriginEvidence::MempoolPoolAttribution,
                                "Example Pool", 0U);
    animation.tick(350U);
  }
  renderer.render(canvas, state, animation.active() ? &animation : nullptr);
  std::ofstream output(options.output, std::ios::binary | std::ios::trunc);
  if (!output) {
    std::cerr << "cannot open output path\n";
    return 4;
  }
  output << canvas.finish();
  if (!output.good()) {
    std::cerr << "failed to write SVG\n";
    return 5;
  }
  std::cout << "wrote " << options.width << "x" << options.height << " " << options.kind
            << " SVG to " << options.output << '\n';
  return 0;
}
