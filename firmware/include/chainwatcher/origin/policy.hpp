// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <string_view>

#include "chainwatcher/sources/interfaces.hpp"

namespace chainwatcher {

enum class CelebrationStyle : std::uint8_t {
  OrdinaryNewBlock,
  SubtleAttribution,
  ProvisionalAnnouncement,
  FullVerified,
  ReorgCorrection,
};

struct OriginPresentation {
  std::string badge;
  CelebrationStyle style{CelebrationStyle::OrdinaryNewBlock};
  bool persistent{false};
};

[[nodiscard]] OriginPresentation origin_presentation(BlockOriginEvidence evidence,
                                                     std::string_view identity,
                                                     BlockOriginEvidence configured_threshold);

class MempoolPoolAttributionDetector final : public IBlockOriginDetector {
public:
  explicit MempoolPoolAttributionDetector(std::string expected_slug)
      : expected_slug_(std::move(expected_slug)) {}
  [[nodiscard]] OriginAssessment evaluate(const ConfirmedBlock& block) const override;

private:
  std::string expected_slug_;
};

class StratumJobCoinbaseMatcher final : public IBlockOriginDetector {
public:
  [[nodiscard]] OriginAssessment evaluate(const ConfirmedBlock& block) const override;
  [[nodiscard]] Result<void> configure_live_matching() const;
};

} // namespace chainwatcher
