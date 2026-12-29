#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <map>
#include <string>
#include <string_view>

namespace raid
{
// Matter Array percentages by tier, in thousandths of a percent.
// https://stfcdata.de/?id=1227320105&page=schiff
inline std::optional<double> ReaverRate(int tier)
{
  constexpr std::array rates{10, 16, 23, 29, 36, 42, 49, 55, 61, 68, 74, 81, 87, 94, 100};
  if (tier < 1 || tier > static_cast<int>(rates.size()))
    return {};
  return rates[static_cast<size_t>(tier - 1)] / 100000.0;
}

// Match the raid ability, excluding the separate Sigma Feast priority bonus.
inline bool IsRaidAbility(bool reaver, int64_t id)
{ return id == (reaver ? 390670439 : 1492898704); }

// Ability values are fractional boosts. Cargo capacity already includes its own modifiers.
struct Boosts {
  double ft = 0;
  double ct = 0;
  double sloan = 0;
  double betor = 0;
  double archives = 0;
  double refit = 0;

  double Effective(double base, bool reaver) const
  { return base * (1.0 + (reaver ? ct : ft + sloan + betor + archives + refit)); }
};

inline constexpr double kAssimilatedRefit = 0.30;

inline bool AssimilatedAmalgam(std::string_view normalized, int64_t hull, int64_t amalgam)
{
  return normalized.contains("ASSIMILAT") && (hull == amalgam || (!hull && normalized.contains("AMALGAM")));
}

inline constexpr int64_t kOrion = 1338824773;
inline constexpr int64_t kTranslocator = 1005637686;
inline constexpr int64_t kBetor = 1577339063;
inline constexpr int64_t kSloan = 3132305419;
inline constexpr int64_t kCombatScavengerSkill = 492252952;

// Prefer the current game value. Some bonus entries have a zero MaxValue or use percentage points.
inline double RankedBoost(double current, double maximum, double expected_max, double fallback)
{
  if (current > 0 && current <= maximum && std::abs(maximum - expected_max) < 1e-5)
    return current;
  if (current > 0 && current <= maximum && std::abs(maximum - 100 * expected_max) < 1e-5)
    return current / 100;
  return fallback;
}

// Level tables for missing ranked buff data. The Orion ability unlocks at T8, before level 36.
inline double Orion(int tier, int level)
{
  constexpr std::array percent{25, 30, 35, 40, 40, 45, 50, 55, 55, 60, 70, 80, 80,
                               80, 80, 90, 100, 110, 110, 120, 120, 130, 130, 130, 130, 150};
  return tier >= 8 && level >= 35 && level <= 60 ? percent[level - 35] / 100.0 : 0;
}

inline double Translocator(int level)
{
  constexpr std::array tenths{100, 125, 150, 175, 200, 250, 300, 325, 375, 400, 450, 500};
  return level > 0 && level <= 60 ? tenths[(level - 1) / 5] / 1000.0 : 0;
}

inline double Betor(int rank)
{
  constexpr std::array percent{10, 14, 22, 34, 50};
  return rank >= 1 && rank <= 5 ? percent[rank - 1] / 100.0 : 0;
}

inline double Sloan(int level)
{
  constexpr std::array percent{4, 6, 7, 9, 11, 14, 16, 19, 21, 25, 28, 32, 35, 40, 50};
  return level >= 1 && level <= 15 ? percent[level - 1] / 100.0 : 0;
}

// Decimal percentages in the UI and settings. Empty means automatic and zero is an explicit override.
inline std::optional<double> Percent(std::string text, bool base)
{
  if (text.empty() || text.size() > 18 || text.find_first_not_of("0123456789.,") != text.npos)
    return {};
  std::replace(text.begin(), text.end(), ',', '.');
  double value = 0;
  auto result = std::from_chars(text.data(), text.data() + text.size(), value, std::chars_format::fixed);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value > (base ? 100 : 10000))
    return {};
  return value / 100.0;
}

// A session cargo limit is a whole unit count, never a percentage. Blank restores the live hold.
inline std::optional<int64_t> CargoOverride(std::string_view text)
{
  if (text.empty())
    return int64_t{0};
  int64_t value = 0;
  auto result = std::from_chars(text.data(), text.data() + text.size(), value);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value <= 0)
    return {};
  return value;
}

using Edits = std::map<std::string, std::string>;

inline Edits ReadEdits(std::string_view text)
{
  Edits edits;
  while (!text.empty()) {
    const auto entry = text.substr(0, text.find(';'));
    const auto eq = entry.find('=');
    if (eq != entry.npos && eq > 0) {
      auto key = std::string(entry.substr(0, eq));
      auto value = std::string(entry.substr(eq + 1));
      if (!key.ends_with(".Extra") && Percent(value, key.ends_with(".base")))
        edits[key] = value;
    }
    text.remove_prefix(std::min(text.size(), entry.size() + 1));
  }
  return edits;
}

// Keep old workarounds in the file but require explicit opt-in after adding the full Archive and refit.
inline std::string ManualKey(std::string_view ship, std::string_view field)
{ return "manual." + std::string(ship) + "." + std::string(field); }

inline std::string WriteEdits(const Edits& edits)
{
  std::string text;
  for (const auto& [key, value] : edits)
    if (!value.empty())
      text += key + "=" + value + ";";
  return text;
}

// The same 30% value occurs in Archives and in refit research. Identify the source by
// its project reward or name before using the live research level.
inline constexpr std::array<int64_t, 2> kThirtyEffects{788973117, 1108098126};

struct RefitProject {
  int64_t project = 0, effect = 0;
  bool ambiguous = false;

  void Consider(int64_t id, int64_t buff, bool identified)
  {
    if (!identified || id <= 0 || !std::ranges::contains(kThirtyEffects, buff))
      return;
    if (project && (id != project || buff != effect))
      ambiguous = true;
    project = id;
    effect = buff;
  }
  bool Known() const { return project > 0 && !ambiguous; }
};

// Same-condition effects observed on the account. Two 30% entries include the refit and
// two 50% entries can include Sloan. Each Archive node contributes at most once.
struct ArchiveNodes {
  bool first = false;
  std::array<bool, 2> thirties{}, fifties{};

  void Observe(int64_t id, double value)
  {
    if (std::abs(value - 0.2) < 1e-6 && id == 2274033434LL)
      first = true;
    if (std::abs(value - 0.3) < 1e-6) {
      thirties[0] |= id == kThirtyEffects[0];
      thirties[1] |= id == kThirtyEffects[1];
    }
    if (std::abs(value - 0.5) < 1e-6) {
      fifties[0] |= id == 3949412156LL;
      fifties[1] |= id == 3132957227LL;
    }
  }

  bool BothThirties() const { return thirties[0] && thirties[1]; }

  std::optional<double> Total(std::optional<double> refit, std::optional<double> sloan,
                              int64_t refit_effect = 0) const
  {
    if (!first)
      return {};
    const bool known = std::ranges::contains(kThirtyEffects, refit_effect);
    const auto middle = (thirties[0] && refit_effect != kThirtyEffects[0])
                        + (thirties[1] && refit_effect != kThirtyEffects[1]);
    const auto last = fifties[0] + fifties[1];
    // A single shared value is conclusive only if the other source is known to be inactive.
    if ((!known && middle == 1 && refit != 0.0) || (last == 1 && sloan != 0.0) || (last && !middle))
      return {};
    return 0.2 + (middle ? 0.3 : 0.0) + (last ? 0.5 : 0.0);
  }
};

struct Plan {
  int64_t special = 0;
  int64_t ordinary = 0;
  int64_t next = 0;
  int64_t Total() const { return special + ordinary; }
};

inline int64_t Trips(int64_t amount, int64_t cargo)
{
  return amount / cargo + (amount % cargo != 0);
}

// Bonus is a fraction of the eligible balance after loading. No ordinary ship for Sigma.
inline std::optional<Plan> Calculate(int64_t amount, int64_t cargo, double bonus, int64_t ordinary = 0)
{
  if (amount < 0 || cargo <= 0 || ordinary < 0 || !(bonus >= 0 && bonus <= 1))
    return {};
  Plan plan;
  while (amount > 0) {
    const auto rest = std::max<int64_t>(0, amount - cargo);
    const double raw = rest * bonus;
    const auto extra = raw >= static_cast<double>(rest) ? rest : static_cast<int64_t>(raw);
    if (ordinary > cargo && extra < ordinary - cargo) {
      if (!plan.special)
        plan.next = std::min(amount, ordinary);
      plan.ordinary = Trips(amount, ordinary);
      break;
    }
    if (!plan.special)
      plan.next = amount - (rest - extra);
    if (!extra) {
      plan.special += Trips(amount, cargo);
      break;
    }
    // Avoid blocking Unity for pathological settings.
    if (++plan.special > 200000)
      return {};
    amount = rest - std::min(rest, extra);
  }
  return plan;
}

// Optional effective percentage by dock, e.g. "1=0.01,3=0.015".
inline std::optional<double> Override(std::string_view values, int dock)
{
  while (!values.empty()) {
    auto entry = values.substr(0, values.find(','));
    values.remove_prefix(std::min(values.size(), entry.size() + 1));
    while (entry.starts_with(' '))
      entry.remove_prefix(1);
    const auto* end = entry.data() + entry.size();
    int index = 0;
    auto key = std::from_chars(entry.data(), end, index);
    if (key.ec != std::errc{} || key.ptr == end || *key.ptr != '=' || index != dock)
      continue;
    double percent = 0;
    auto value = std::from_chars(key.ptr + 1, end, percent);
    if (value.ec == std::errc{} && value.ptr == end && percent >= 0 && percent <= 100)
      return percent / 100;
  }
  return {};
}
} // namespace raid
