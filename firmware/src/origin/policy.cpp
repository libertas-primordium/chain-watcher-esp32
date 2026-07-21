// SPDX-License-Identifier: Apache-2.0
#include "chainwatcher/origin/policy.hpp"

#include <algorithm>
#include <cctype>

namespace chainwatcher {
namespace {

[[nodiscard]] std::string uppercase_identity(const std::string_view identity) {
  std::string output;
  output.reserve(std::min<std::size_t>(identity.size(), 32U));
  for (const char character : identity.substr(0U, 32U)) {
    output.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(character))));
  }
  return output;
}

[[nodiscard]] bool equal_slug(const std::string_view lhs, const std::string_view rhs) {
  if (lhs.size() != rhs.size()) {
    return false;
  }
  for (std::size_t index = 0; index < lhs.size(); ++index) {
    if (std::tolower(static_cast<unsigned char>(lhs[index])) !=
        std::tolower(static_cast<unsigned char>(rhs[index]))) {
      return false;
    }
  }
  return true;
}

} // namespace

OriginPresentation origin_presentation(const BlockOriginEvidence evidence,
                                       const std::string_view identity,
                                       const BlockOriginEvidence configured_threshold) {
  const bool meets_threshold =
      static_cast<std::uint8_t>(evidence) >= static_cast<std::uint8_t>(configured_threshold);
  const std::string name = uppercase_identity(identity.empty() ? "POOL" : identity);
  switch (evidence) {
  case BlockOriginEvidence::Unknown:
    return {"", CelebrationStyle::OrdinaryNewBlock, false};
  case BlockOriginEvidence::MempoolPoolAttribution:
    return {"API ATTRIBUTION: " + name,
            meets_threshold ? CelebrationStyle::SubtleAttribution
                            : CelebrationStyle::OrdinaryNewBlock,
            false};
  case BlockOriginEvidence::PoolAnnouncement:
    return {"POOL ANNOUNCED BLOCK",
            meets_threshold ? CelebrationStyle::ProvisionalAnnouncement
                            : CelebrationStyle::OrdinaryNewBlock,
            false};
  case BlockOriginEvidence::CoinbaseFingerprintMatch:
    return {"LIKELY POOL BLOCK",
            meets_threshold ? CelebrationStyle::FullVerified : CelebrationStyle::OrdinaryNewBlock,
            true};
  case BlockOriginEvidence::ExactStratumJobMatch:
    return {"POOL JOB CONFIRMED",
            meets_threshold ? CelebrationStyle::FullVerified : CelebrationStyle::OrdinaryNewBlock,
            true};
  case BlockOriginEvidence::LocalSubmitAccepted:
    return {"LOCAL POOL FOUND BLOCK",
            meets_threshold ? CelebrationStyle::FullVerified : CelebrationStyle::OrdinaryNewBlock,
            true};
  }
  return {"", CelebrationStyle::OrdinaryNewBlock, false};
}

OriginAssessment MempoolPoolAttributionDetector::evaluate(const ConfirmedBlock& block) const {
  OriginAssessment assessment;
  if (!block.valid || expected_slug_.empty() || block.pool_slug.empty() ||
      !equal_slug(expected_slug_, block.pool_slug.view())) {
    return assessment;
  }
  assessment.valid = true;
  assessment.block_hash = block.hash;
  assessment.evidence = BlockOriginEvidence::MempoolPoolAttribution;
  (void)assessment.identity.set(block.pool_name.empty() ? block.pool_slug.view()
                                                        : block.pool_name.view());
  (void)assessment.reason.set("third-party API pool slug matched");
  return assessment;
}

OriginAssessment StratumJobCoinbaseMatcher::evaluate(const ConfirmedBlock& block) const {
  (void)block;
  return {};
}

Result<void> StratumJobCoinbaseMatcher::configure_live_matching() const {
  return Result<void>::failure(Error::make(ErrorCode::UnsupportedInPrototype, "origin",
                                           "live Stratum job/coinbase matching is deferred; "
                                           "synthetic policy fixtures remain available"));
}

} // namespace chainwatcher
