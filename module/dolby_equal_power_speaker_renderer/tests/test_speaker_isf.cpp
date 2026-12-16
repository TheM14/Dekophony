#include "isf_parameters.h"

#include <algorithm>
#include <cstdio>

namespace {

int failures = 0;

void check(bool passed, const char* name) {
    if (!passed) {
        std::fprintf(stderr, "FAIL: %s\n", name);
        ++failures;
    }
}

// The compiled-in ISF tables must be complete: six configurations, twelve
// layout descriptors, four layout groups, 73 paired column flags, and exact
// matrix coefficients.
void test_isf_parameters() {
    const dekophony::oamd::IsfParameters* params = dekophony::oamd::isf_parameters();
    check(params != nullptr, "metadata params");
    if (params == nullptr) {
        std::fprintf(stderr, "  %s\n", dekophony::oamd::isf_parameters_error());
        return;
    }
    check(params->configs.size() == 6, "six ISF configurations");
    check(params->layouts.size() == 12, "twelve ISF layout descriptors");
    check(!params->layout_groups.floor_a.empty() && !params->layout_groups.floor_b.empty() &&
              !params->layout_groups.height.empty() &&
              !params->layout_groups.additional.empty(),
          "four layout groups");
    check(!params->paired_columns.empty(), "paired column flags");
    for (const dekophony::oamd::IsfConfig& config : params->configs) {
        check(config.counts[4] == static_cast<int>(config.primary_row_map.size()),
              "isf row count");
        // Every configuration stores its basis with a 73-column row stride.
        check(config.matrix.size() ==
                  static_cast<std::size_t>(config.counts[4]) * 73u,
              "isf matrix size");
    }
    const dekophony::oamd::IsfLayout* layout20 = params->layout("20");
    const dekophony::oamd::IsfLayout* layout916 = params->layout("916");
    check(layout20 != nullptr && layout20->output_count == 2 &&
              layout20->compensation_value == -4.5,
          "2.0 layout descriptor");
    check(layout916 != nullptr && layout916->output_count == 16 &&
              layout916->compensation_value == 0.0,
          "9.1.6 layout descriptor");
    check(params->layout("60") != nullptr && params->layout("60")->output_count == 6 &&
              params->layout("60")->compensation_value == -1.5,
          "6.0 layout descriptor");
    check(!params->layout("unknown"), "unknown layout descriptor");

    // Exact table contents: the config counts and the first coefficients pin
    // the reference data, and the row/column structure follows from them.
    const dekophony::oamd::IsfConfig& first = params->configs[0];
    check(first.counts[0] == 3 && first.counts[1] == 1 && first.counts[2] == 0 &&
              first.counts[3] == 0 && first.counts[4] == 4,
          "first config counts");
    check(first.matrix.size() == 4u * 73u && first.matrix[0] == 0.806554496f &&
              first.matrix[1] == 0.55179733f && first.matrix[15] == -0.280463845f,
          "first config coefficients");
    check(first.primary_row_map.size() == 4 && first.primary_row_map[3] == 3 &&
              first.secondary_row_map.size() == 4 && first.secondary_row_map[3] == 3,
          "first config row maps");
    const dekophony::oamd::IsfConfig& last = params->configs[5];
    check(last.counts[0] == 15 && last.counts[1] == 9 && last.counts[2] == 5 &&
              last.counts[3] == 1 && last.counts[4] == 30 &&
              last.matrix.size() == 30u * 73u,
          "last config shape");

    check(params->layout("20")->output_ids.size() == 37 &&
              params->layout("20")->output_ids[0] == 0 &&
              params->layout("20")->output_ids[1] == 1 &&
              params->layout("20")->output_ids[2] == 0,
          "layout output ids");
    check(params->layout_groups.floor_a.size() == 6 &&
              params->layout_groups.floor_b.size() == 7 &&
              params->layout_groups.height.size() == 6 &&
              params->layout_groups.additional.size() == 5,
          "layout group sizes");
    check(params->layout_groups.floor_a[1].selector == 1 &&
              params->layout_groups.floor_a[1].begin == 1 &&
              params->layout_groups.floor_a[1].end == 3,
          "layout group record");
    const std::size_t paired = static_cast<std::size_t>(
        std::count(params->paired_columns.begin(), params->paired_columns.end(), true));
    check(params->paired_columns.size() == 73 && paired == 67, "paired column flags");
}

}  // namespace

int main() {
    test_isf_parameters();
    return failures == 0 ? 0 : 1;
}
