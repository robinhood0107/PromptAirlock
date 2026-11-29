#include "fake_vault.hpp"
#include "prompt_airlock/core/grade.hpp"
#include "prompt_airlock/core/policy.hpp"
#include "prompt_airlock/core/privacy.hpp"
#include "prompt_airlock/core/prompt.hpp"
#include "prompt_airlock/core/request_params.hpp"
#include "prompt_airlock/core/restore.hpp"
#include "prompt_airlock/core/research.hpp"
#include "prompt_airlock/core/sha256.hpp"
#include "prompt_airlock/core/strategy.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

namespace pc = prompt_airlock::core;
using Clock = std::chrono::steady_clock;

constexpr std::size_t cases_per_domain = 50;
constexpr std::size_t domain_count = 4;
constexpr std::size_t sample_count = cases_per_domain * domain_count;
constexpr std::size_t fact_count = 6;

static_assert(!std::is_default_constructible_v<pc::ResearchOnly>);
static_assert(!std::is_constructible_v<pc::PrivacyStrategy, pc::PrivacyStrategyKind>);

struct Sample {
    std::string id;
    std::string work;
    std::string role;
    std::string units;
    std::string amount;
    std::string deadline;
    std::string email;
    std::string phone;
    std::string prompt;
    std::array<std::string, fact_count> facts;
};

enum class ModeKind { NoProtection, Redaction, TypeMask, UniquePseudonym };

struct Mode {
    const char* name;
    ModeKind kind;
    pc::PrivacyStrategy strategy;
};

struct Metrics {
    std::size_t success = 0;
    std::size_t failure = 0;
    std::size_t fact_fields = 0;
    std::size_t raw_marker_hits = 0;
    std::size_t raw_cases = 0;
    std::size_t mock_echoes = 0;
    std::size_t restore_applicable = 0;
    std::size_t restore_exact = 0;
    std::size_t restored_fact_fields = 0;
    std::vector<double> protect_ms;
    std::vector<double> restore_ms;
};

std::string padded(std::size_t value, std::size_t width) {
    auto result = std::to_string(value);
    if (result.size() < width) {
        result.insert(0, width - result.size(), '0');
    }
    return result;
}

Sample make_sample(std::size_t index) {
    constexpr std::array<std::string_view, domain_count> work_names{"계약", "정산", "일정", "구매"};
    constexpr std::array<std::string_view, domain_count> role_names{
        "계약 담당자", "정산 담당자", "일정 담당자", "구매 담당자"};
    constexpr std::array<std::string_view, domain_count> prefixes{"CTR", "SET", "SCH", "BUY"};

    const auto domain = index / cases_per_domain;
    const auto local_id = index % cases_per_domain + 1;
    const auto due_day = index % 28 + 1;

    Sample sample;
    sample.id = std::string(prefixes[domain]) + "-" + padded(local_id, 3);
    sample.work = std::string(work_names[domain]);
    sample.role = std::string(role_names[domain]);
    sample.units = std::to_string(index % 50 + 1);
    sample.amount = std::to_string(10000 + index * 137);
    sample.deadline = "2026-12-" + padded(due_day, 2);
    sample.email = "staff" + padded(index + 1, 4) + "@example.test";
    sample.phone = "010-0000-" + padded(index + 1, 4);
    sample.prompt = "업무=" + sample.work + " 요청ID=" + sample.id + " 역할=" + sample.role + " 수량=" +
                    sample.units + " 합계=" + sample.amount + "원 기한=" + sample.deadline + " 담당자이메일=" +
                    sample.email + " 연락처=" + sample.phone;
    sample.facts = {sample.work, sample.id, sample.role, "수량=" + sample.units,
                    "합계=" + sample.amount + "원", "기한=" + sample.deadline};
    return sample;
}

bool add_detection(std::string_view text, std::string_view marker, pc::EntityType type,
                   std::vector<pc::EntitySpan>& detections) {
    const auto begin = text.find(marker);
    if (begin == std::string_view::npos || text.find(marker, begin + marker.size()) != std::string_view::npos) {
        return false;
    }
    const auto span = pc::ByteSpan::make(pc::Utf8ByteOffset{begin}, pc::Utf8ByteOffset{begin + marker.size()});
    if (!span) {
        return false;
    }
    auto entity = pc::EntitySpan::make(text, pc::SegmentIndex{0}, *span, type, pc::DetectorKind::Pattern);
    if (!entity) {
        return false;
    }
    detections.push_back(std::move(*entity));
    return true;
}

bool make_detections(const Sample& sample, std::vector<pc::EntitySpan>& detections) {
    return add_detection(sample.prompt, sample.email, pc::EntityType::Email, detections) &&
           add_detection(sample.prompt, sample.phone, pc::EntityType::KoreanPhone, detections) &&
           detections.size() == 2;
}

std::optional<pc::PolicyCheckedPrompt> checked_prompt(const Sample& sample,
                                                      std::span<const pc::EntitySpan> detections,
                                                      const pc::Policy& policy) {
    std::vector<pc::SensitiveText> parts;
    parts.push_back(pc::SensitiveText::copy_of(sample.prompt));

    pc::PromptDocumentBuilder builder;
    builder.add_message(pc::MessageRole::User, pc::ContentForm::String, std::move(parts));
    auto document = std::move(builder).build();
    if (!document) {
        return std::nullopt;
    }
    auto params = pc::RequestParams::create({}, pc::OutputTokenCap::standard());
    if (!params) {
        return std::nullopt;
    }
    auto grade = pc::resolve_grade(pc::GradePolicy::OOnly, {});
    if (!grade) {
        return std::nullopt;
    }
    auto raw = pc::RawPrompt::create(std::move(*document), std::move(*params), std::move(*grade));
    auto checked = pc::check_policy(std::move(raw), detections, policy);
    if (!checked) {
        return std::nullopt;
    }
    return std::move(*checked);
}

std::string protected_text(const pc::ProtectedPrompt& prompt) {
    return std::string(prompt.document().segments()[0].text());
}

std::size_t count_occurrences(std::string_view text, std::string_view value) {
    std::size_t count = 0;
    std::size_t offset = 0;
    while ((offset = text.find(value, offset)) != std::string_view::npos) {
        ++count;
        offset += value.size();
    }
    return count;
}

std::size_t fact_fields_present(std::string_view text, const Sample& sample) {
    return static_cast<std::size_t>(std::count_if(sample.facts.begin(), sample.facts.end(), [&](const auto& fact) {
        return text.find(fact) != std::string_view::npos;
    }));
}

double percentile(std::vector<double> values, double quantile) {
    if (values.empty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const auto rounded = quantile * static_cast<double>(values.size() - 1) + 0.5;
    const auto index = std::min(static_cast<std::size_t>(rounded), values.size() - 1);
    return values[index];
}

void hash_text(pc::Sha256& hash, std::string_view text) {
    hash.update(std::as_bytes(std::span<const char>(text.data(), text.size())));
    const std::array<std::byte, 1> separator{std::byte{0}};
    hash.update(separator);
}

bool transform_matches(ModeKind kind, std::string_view original, std::string_view transformed,
                       std::size_t raw_hits, std::size_t token_count, std::size_t issued) {
    switch (kind) {
        case ModeKind::NoProtection:
            return transformed == original && raw_hits == 2 && token_count == 0 && issued == 0;
        case ModeKind::Redaction:
            return raw_hits == 0 && token_count == 0 && issued == 0 &&
                   count_occurrences(transformed, "⟦REDACTED⟧") == 2;
        case ModeKind::TypeMask:
            return raw_hits == 0 && token_count == 0 && issued == 0 &&
                   count_occurrences(transformed, "⟦EMAIL⟧") == 1 &&
                   count_occurrences(transformed, "⟦KOREAN_PHONE⟧") == 1;
        case ModeKind::UniquePseudonym: {
            if (raw_hits != 0 || token_count != 2 || issued != 2) {
                return false;
            }
            const auto tokens = pc::scan_tokens(transformed);
            return tokens.size() == 2 && tokens[0].token != tokens[1].token;
        }
    }
    return false;
}

void print_metrics(const Mode& mode, const Metrics& metrics, std::size_t denominator) {
    const auto protect_p50 = percentile(metrics.protect_ms, 0.50);
    const auto protect_p95 = percentile(metrics.protect_ms, 0.95);
    if (mode.kind == ModeKind::UniquePseudonym) {
        const auto restore_p50 = percentile(metrics.restore_ms, 0.50);
        const auto restore_p95 = percentile(metrics.restore_ms, 0.95);
        std::printf("mode=%s denominator=%zu success=%zu failure=%zu facts=%zu/%zu raw_markers=%zu raw_cases=%zu "
                    "mock_echoes=%zu restore_applicable=%zu/%zu restore_exact=%zu/%zu restored_facts=%zu/%zu "
                    "protect_p50_ms=%.3f protect_p95_ms=%.3f restore_p50_ms=%.3f restore_p95_ms=%.3f\n",
                    mode.name, denominator, metrics.success, metrics.failure, metrics.fact_fields,
                    denominator * fact_count, metrics.raw_marker_hits, metrics.raw_cases, metrics.mock_echoes,
                    metrics.restore_applicable, denominator, metrics.restore_exact, denominator,
                    metrics.restored_fact_fields, denominator * fact_count, protect_p50, protect_p95,
                    restore_p50, restore_p95);
    } else {
        std::printf("mode=%s denominator=%zu success=%zu failure=%zu facts=%zu/%zu raw_markers=%zu raw_cases=%zu "
                    "mock_echoes=%zu restore_applicable=%zu/%zu restore_exact=NA protect_p50_ms=%.3f "
                    "protect_p95_ms=%.3f restore_p50_ms=NA restore_p95_ms=NA\n",
                    mode.name, denominator, metrics.success, metrics.failure, metrics.fact_fields,
                    denominator * fact_count, metrics.raw_marker_hits, metrics.raw_cases, metrics.mock_echoes,
                    metrics.restore_applicable, denominator, protect_p50, protect_p95);
    }
}

int run() {
    const auto research = pc::make_research_only();
    const std::array<Mode, 4> modes{
        Mode{"A_no_protection_baseline", ModeKind::NoProtection, pc::PrivacyStrategy::no_protection(research)},
        Mode{"B_redaction", ModeKind::Redaction, pc::PrivacyStrategy::redaction()},
        Mode{"C_type_mask", ModeKind::TypeMask, pc::PrivacyStrategy::type_mask()},
        Mode{"D_unique_pseudonym", ModeKind::UniquePseudonym, pc::PrivacyStrategy::unique_pseudonym()},
    };

    std::vector<Sample> samples;
    std::vector<std::vector<pc::EntitySpan>> detections;
    samples.reserve(sample_count);
    detections.reserve(sample_count);
    pc::Sha256 input_hash;
    pc::Sha256 detection_hash;
    bool inputs_valid = true;
    std::array<std::size_t, domain_count> per_domain{};
    for (std::size_t index = 0; index < sample_count; ++index) {
        samples.push_back(make_sample(index));
        const auto domain = index / cases_per_domain;
        ++per_domain[domain];
        hash_text(input_hash, samples.back().prompt);

        std::vector<pc::EntitySpan> found;
        if (!make_detections(samples.back(), found)) {
            inputs_valid = false;
        }
        for (const auto& item : found) {
            const auto begin = std::to_string(item.span().begin().value());
            const auto end = std::to_string(item.span().end().value());
            const auto type = std::to_string(static_cast<unsigned>(item.type()));
            hash_text(detection_hash, begin + ":" + end + ":" + type);
        }
        detections.push_back(std::move(found));
    }

    const auto input_fingerprint = input_hash.finish_hex();
    const auto detection_fingerprint = detection_hash.finish_hex();
    bool domain_counts_ok = true;
    for (const auto count : per_domain) {
        domain_counts_ok = domain_counts_ok && count == cases_per_domain;
    }
    std::printf("dataset=synthetic-korean-work-v1 cases=%zu domains=%zu per_domain=%zu comparisons=%zu facts_per_case=%zu "
                "same_detection_input=true detector_spans_per_case=2 mock_echo=in_memory network_calls=0 "
                "file_inputs=0 raw_outputs=0\n",
                sample_count, domain_count, cases_per_domain, sample_count * modes.size(), fact_count);
    std::printf("input_sha256=%s detection_sha256=%s fixed_seed=32220261129 self_check=%s\n",
                input_fingerprint.c_str(), detection_fingerprint.c_str(),
                (inputs_valid && domain_counts_ok) ? "pass" : "fail");

    bool all_pass = inputs_valid && domain_counts_ok && samples.size() == sample_count &&
                    detections.size() == sample_count;
    for (const auto& mode : modes) {
        Metrics metrics;
        metrics.protect_ms.reserve(sample_count);
        if (mode.kind == ModeKind::UniquePseudonym) {
            metrics.restore_ms.reserve(sample_count);
        }
        for (std::size_t index = 0; index < sample_count; ++index) {
            const auto& sample = samples[index];
            const auto& found = detections[index];
            pa_test::FakeVault vault(0x32220261129ULL + static_cast<std::uint64_t>(index));
            const auto policy = pc::Policy::research(research, mode.strategy);

            const auto start = Clock::now();
            auto checked = checked_prompt(sample, found, policy);
            if (!checked) {
                const auto end = Clock::now();
                metrics.protect_ms.push_back(std::chrono::duration<double, std::milli>(end - start).count());
                ++metrics.failure;
                continue;
            }
            auto protected_prompt = pc::protect(std::move(*checked), vault);
            const auto end = Clock::now();
            metrics.protect_ms.push_back(std::chrono::duration<double, std::milli>(end - start).count());
            if (!protected_prompt) {
                ++metrics.failure;
                continue;
            }

            const auto outgoing = protected_text(*protected_prompt);
            const auto raw_hits = count_occurrences(outgoing, sample.email) + count_occurrences(outgoing, sample.phone);
            metrics.raw_marker_hits += raw_hits;
            if (raw_hits > 0) {
                ++metrics.raw_cases;
            }

            const auto tokens = pc::scan_tokens(outgoing);
            const auto mock_response = std::string("Mock reply: ") + outgoing;
            const auto mock_facts = fact_fields_present(mock_response, sample);
            metrics.fact_fields += mock_facts;
            ++metrics.mock_echoes;

            bool transform_ok = transform_matches(mode.kind, sample.prompt, outgoing, raw_hits, tokens.size(),
                                                  vault.issued());
            bool restore_ok = mode.kind != ModeKind::UniquePseudonym;
            if (mode.kind == ModeKind::UniquePseudonym) {
                const auto restore_start = Clock::now();
                const auto response_detections = std::vector<pc::EntitySpan>{};
                auto response = pc::check_response(pc::SensitiveText::copy_of(mock_response), response_detections);
                bool exact = false;
                std::size_t restored_facts = 0;
                if (response) {
                    auto plan = pc::plan_restore(*response);
                    if (plan && !plan->occurrences.empty()) {
                        ++metrics.restore_applicable;
                        auto restored = pc::apply_restore(std::move(*response), *plan, vault);
                        if (restored) {
                            const auto expected = std::string("Mock reply: ") + sample.prompt;
                            exact = restored->view() == expected;
                            restored_facts = fact_fields_present(restored->view(), sample);
                            metrics.restored_fact_fields += restored_facts;
                        }
                    }
                }
                const auto restore_end = Clock::now();
                metrics.restore_ms.push_back(
                    std::chrono::duration<double, std::milli>(restore_end - restore_start).count());
                if (exact) {
                    ++metrics.restore_exact;
                }
                restore_ok = exact && restored_facts == fact_count;
            }

            const bool facts_ok = mock_facts == fact_count;
            if (transform_ok && facts_ok && restore_ok) {
                ++metrics.success;
            } else {
                ++metrics.failure;
            }
        }
        all_pass = all_pass && metrics.success == sample_count && metrics.failure == 0 &&
                   metrics.fact_fields == sample_count * fact_count;
        print_metrics(mode, metrics, sample_count);
    }
    std::printf("external_provider_calls=0 real_data=0 actual_model_quality_claim=0 all_self_checks=%s\n",
                all_pass ? "pass" : "fail");
    return all_pass ? 0 : 1;
}

}  // namespace

int main() {
    try {
        return run();
    } catch (...) {
        std::fputs("fatal=local_measurement_error\n", stderr);
        return 2;
    }
}
