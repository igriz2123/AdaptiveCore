#include "../src/index/PGMIndex.h"

#include "TestCheck.h"
#include <cmath>
#include <vector>

void test_pgm_index_construction() {
    PGMIndex default_index;
    PGMIndex configured_index(8);

    CHECK(default_index.error_bound() == 32);
    CHECK(configured_index.error_bound() == 8);
    CHECK(default_index.size() == 0);
    CHECK(configured_index.size() == 0);
    CHECK(default_index.segments().empty());
}

void test_piecewise_linear_segment_structure() {
    const PGMIndex::PiecewiseLinearSegment segment{
        10, 100, 0.5, -5.0, 4, 20};

    CHECK(segment.first_key == 10);
    CHECK(segment.last_key == 100);
    CHECK(segment.slope == 0.5);
    CHECK(segment.intercept == -5.0);
    CHECK(segment.starting_position == 4);
    CHECK(segment.ending_position == 20);
}

void test_empty_model() {
    PGMIndex index(0);
    index.load_sorted_entries_for_testing({});

    CHECK(index.size() == 0);
    CHECK(index.segments().empty());
}

void test_single_entry_model() {
    PGMIndex index(0);
    index.load_sorted_entries_for_testing({{42, "answer"}});

    CHECK(index.size() == 1);
    CHECK(index.segments().size() == 1);
    const auto& segment = index.segments().front();
    CHECK(segment.first_key == 42);
    CHECK(segment.last_key == 42);
    CHECK(segment.slope == 0.0);
    CHECK(segment.intercept == 0.0);
    CHECK(segment.starting_position == 0);
    CHECK(segment.ending_position == 0);
}

void test_sequential_model_metadata() {
    PGMIndex index(0);
    index.load_sorted_entries_for_testing(
        {{30, "thirty"}, {10, "ten"}, {20, "twenty"}});

    CHECK(index.size() == 3);
    CHECK(index.segments().size() == 1);
    const auto& segment = index.segments().front();
    CHECK(segment.first_key == 10);
    CHECK(segment.last_key == 30);
    CHECK(std::abs(segment.slope - 0.1) < 1e-12);
    CHECK(std::abs(segment.intercept + 1.0) < 1e-12);
    CHECK(segment.starting_position == 0);
    CHECK(segment.ending_position == 2);
}

void test_non_uniform_keys_create_multiple_segments() {
    PGMIndex index(0);
    index.load_sorted_entries_for_testing(
        {{0, "zero"}, {1, "one"}, {10, "ten"}});

    CHECK(index.segments().size() == 2);
    CHECK(index.segments()[0].first_key == 0);
    CHECK(index.segments()[0].last_key == 1);
    CHECK(index.segments()[0].starting_position == 0);
    CHECK(index.segments()[0].ending_position == 1);
    CHECK(index.segments()[1].first_key == 10);
    CHECK(index.segments()[1].last_key == 10);
    CHECK(index.segments()[1].starting_position == 2);
    CHECK(index.segments()[1].ending_position == 2);
}

void test_predictions_stay_within_error_bound() {
    constexpr std::size_t error_bound = 1;
    PGMIndex index(error_bound);
    const std::vector<int> keys = {0, 1, 2, 100};
    index.load_sorted_entries_for_testing(
        {{0, "zero"}, {1, "one"}, {2, "two"}, {100, "one hundred"}});

    for (const auto& segment : index.segments()) {
        for (std::size_t position = segment.starting_position;
             position <= segment.ending_position; ++position) {
            const double prediction =
                segment.slope * static_cast<double>(keys[position]) +
                segment.intercept;
            CHECK(std::abs(prediction - static_cast<double>(position)) <=
                   static_cast<double>(error_bound));
        }
    }

    CHECK(index.segments().size() > 1);
}

void test_duplicate_keys_are_removed() {
    PGMIndex index(0);
    index.load_sorted_entries_for_testing(
        {{20, "old"}, {10, "ten"}, {20, "new"}});

    CHECK(index.size() == 2);
    CHECK(index.segments().size() == 1);
}

void test_empty_and_single_entry_search() {
    PGMIndex empty_index;
    CHECK(!empty_index.find(10).has_value());

    PGMIndex single_entry_index(0);
    single_entry_index.load_sorted_entries_for_testing({{42, "answer"}});
    CHECK(single_entry_index.find(42).value() == "answer");
    CHECK(!single_entry_index.find(41).has_value());
}

void test_boundary_and_missing_key_searches() {
    PGMIndex index(1);
    index.load_sorted_entries_for_testing(
        {{10, "ten"}, {20, "twenty"}, {35, "thirty-five"}, {50, "fifty"}});

    CHECK(index.find(10).value() == "ten");
    CHECK(index.find(50).value() == "fifty");
    CHECK(index.find(35).value() == "thirty-five");
    CHECK(!index.find(9).has_value());
    CHECK(!index.find(51).has_value());
    CHECK(!index.find(30).has_value());
}

void test_search_across_multiple_segments() {
    PGMIndex index(0);
    index.load_sorted_entries_for_testing(
        {{0, "zero"}, {1, "one"}, {2, "two"}, {100, "one hundred"},
         {101, "one hundred one"}, {102, "one hundred two"}});

    CHECK(index.segments().size() == 2);
    for (const auto& entry : std::vector<Index::Entry>{{0, "zero"},
                                                        {1, "one"},
                                                        {2, "two"},
                                                        {100, "one hundred"},
                                                        {101, "one hundred one"},
                                                        {102, "one hundred two"}}) {
        CHECK(index.find(entry.first).value() == entry.second);
    }
    CHECK(!index.find(50).has_value());
}

void test_bounded_error_correction() {
    PGMIndex index(1);
    index.load_sorted_entries_for_testing(
        {{0, "zero"}, {10, "ten"}, {11, "eleven"}, {12, "twelve"}});

    CHECK(index.find(10).value() == "ten");
    CHECK(index.find(11).value() == "eleven");
    CHECK(index.find(12).value() == "twelve");
    CHECK(!index.find(9).has_value());
}

void test_insert_keeps_entries_sorted_and_rebuilds_model() {
    PGMIndex index(0);

    index.insert(30, "thirty");
    CHECK(index.size() == 1);
    CHECK(index.model_rebuild_count_for_testing() == 0);
    CHECK(index.find(30).value() == "thirty");
    CHECK(index.model_rebuild_count_for_testing() == 1);
    CHECK(index.segments().front().first_key == 30);

    index.insert(10, "ten");
    index.insert(20, "twenty");
    index.insert(25, "twenty-five");

    CHECK(index.size() == 4);
    CHECK(index.model_rebuild_count_for_testing() == 1);
    CHECK(index.find(10).value() == "ten");
    CHECK(index.model_rebuild_count_for_testing() == 2);
    CHECK(index.find(20).value() == "twenty");
    CHECK(index.find(25).value() == "twenty-five");
    CHECK(index.find(30).value() == "thirty");
    CHECK(index.segments().front().first_key == 10);
    CHECK(index.segments().back().last_key == 30);
    CHECK(index.segments().front().starting_position == 0);
    CHECK(index.segments().back().ending_position == 3);
}

void test_insert_updates_without_increasing_size() {
    PGMIndex index(0);
    index.insert(20, "old");
    index.insert(10, "ten");
    index.insert(30, "thirty");

    CHECK(index.model_rebuild_count_for_testing() == 0);
    CHECK(index.find(20).value() == "old");
    CHECK(index.model_rebuild_count_for_testing() == 1);
    index.insert(20, "updated");

    CHECK(index.size() == 3);
    CHECK(index.model_rebuild_count_for_testing() == 1);
    CHECK(index.find(20).value() == "updated");
    CHECK(index.find(10).value() == "ten");
    CHECK(index.find(30).value() == "thirty");
    CHECK(index.model_rebuild_count_for_testing() == 2);
}

void test_insert_rebuilds_multiple_segments() {
    PGMIndex index(0);
    index.insert(0, "zero");
    index.insert(1, "one");
    index.insert(2, "two");
    index.insert(100, "one hundred");

    CHECK(index.size() == 4);
    CHECK(index.model_rebuild_count_for_testing() == 0);
    CHECK(index.segments().empty());
    for (const auto& entry : std::vector<Index::Entry>{{0, "zero"},
                                                        {1, "one"},
                                                        {2, "two"},
                                                        {100, "one hundred"}}) {
        CHECK(index.find(entry.first).value() == entry.second);
    }
    CHECK(index.model_rebuild_count_for_testing() == 1);
    CHECK(index.segments().size() == 2);
}

void test_erase_empty_and_missing_key() {
    PGMIndex empty_index;
    CHECK(!empty_index.erase(10));
    CHECK(empty_index.size() == 0);
    CHECK(empty_index.segments().empty());

    PGMIndex index(0);
    index.insert(10, "ten");
    index.insert(20, "twenty");
    CHECK(index.model_rebuild_count_for_testing() == 0);
    CHECK(!index.erase(15));
    CHECK(index.size() == 2);
    CHECK(index.model_rebuild_count_for_testing() == 0);
    CHECK(index.find(10).value() == "ten");
    CHECK(index.find(20).value() == "twenty");
}

void test_erase_boundaries_and_middle() {
    PGMIndex index(0);
    index.insert(10, "ten");
    index.insert(20, "twenty");
    index.insert(30, "thirty");
    index.insert(40, "forty");

    CHECK(index.model_rebuild_count_for_testing() == 0);
    CHECK(index.erase(10));
    CHECK(index.size() == 3);
    CHECK(index.model_rebuild_count_for_testing() == 0);
    CHECK(!index.find(10).has_value());
    CHECK(index.model_rebuild_count_for_testing() == 1);
    CHECK(index.find(20).value() == "twenty");

    CHECK(index.erase(30));
    CHECK(index.size() == 2);
    CHECK(index.model_rebuild_count_for_testing() == 1);
    CHECK(!index.find(30).has_value());
    CHECK(index.model_rebuild_count_for_testing() == 2);
    CHECK(index.find(20).value() == "twenty");
    CHECK(index.find(40).value() == "forty");

    CHECK(index.erase(40));
    CHECK(index.size() == 1);
    CHECK(!index.find(40).has_value());
    CHECK(index.find(20).value() == "twenty");
}

void test_erase_multiple_segments_and_all_keys() {
    PGMIndex index(0);
    for (const auto& entry : std::vector<Index::Entry>{{0, "zero"},
                                                        {1, "one"},
                                                        {2, "two"},
                                                        {100, "one hundred"},
                                                        {101, "one hundred one"},
                                                        {102, "one hundred two"}}) {
        index.insert(entry.first, entry.second);
    }

    CHECK(index.model_rebuild_count_for_testing() == 0);
    CHECK(index.erase(1));
    CHECK(index.erase(100));
    CHECK(index.size() == 4);
    CHECK(index.model_rebuild_count_for_testing() == 0);
    CHECK(!index.find(1).has_value());
    CHECK(index.model_rebuild_count_for_testing() == 1);
    CHECK(!index.find(100).has_value());
    CHECK(index.find(0).value() == "zero");
    CHECK(index.find(102).value() == "one hundred two");
    CHECK(index.segments().front().starting_position == 0);
    CHECK(index.segments().back().ending_position == index.size() - 1);

    CHECK(index.erase(0));
    CHECK(index.erase(2));
    CHECK(index.erase(101));
    CHECK(index.erase(102));
    CHECK(index.size() == 0);
    CHECK(index.model_rebuild_count_for_testing() == 1);
    CHECK(!index.find(101).has_value());
    CHECK(index.model_rebuild_count_for_testing() == 2);
    CHECK(index.segments().empty());
}

void test_range_queries() {
    PGMIndex index(0);
    index.insert(10, "ten");
    index.insert(20, "twenty");
    index.insert(30, "thirty");
    index.insert(40, "forty");

    const std::vector<Index::Entry> middle_entries = {
        {20, "twenty"}, {30, "thirty"}};
    const std::vector<Index::Entry> single_entry = {{30, "thirty"}};
    const std::vector<Index::Entry> all_entries = {
        {10, "ten"}, {20, "twenty"}, {30, "thirty"}, {40, "forty"}};

    CHECK(index.range(20, 30) == middle_entries);
    CHECK(index.range(21, 39) == single_entry);
    CHECK(index.range(15, 15).empty());
    CHECK(index.range(35, 25).empty());
    CHECK(index.range(10, 40) == all_entries);
}

void test_range_after_insert_and_erase() {
    PGMIndex index(0);
    index.insert(100, "one hundred");
    index.insert(0, "zero");
    index.insert(1, "one");
    index.insert(2, "two");
    index.insert(101, "one hundred one");
    index.insert(102, "one hundred two");

    CHECK(index.model_rebuild_count_for_testing() == 0);
    const auto before_erase = index.range(1, 101);
    CHECK(before_erase.size() == 4);
    CHECK(before_erase[0].first == 1);
    CHECK(before_erase[1].first == 2);
    CHECK(before_erase[2].first == 100);
    CHECK(before_erase[3].first == 101);
    CHECK(index.model_rebuild_count_for_testing() == 0);
    CHECK(index.segment_count() == 2);
    CHECK(index.model_rebuild_count_for_testing() == 1);

    CHECK(index.erase(100));
    const auto after_erase = index.range(1, 101);
    CHECK(after_erase.size() == 3);
    CHECK(after_erase[0].first == 1);
    CHECK(after_erase[1].first == 2);
    CHECK(after_erase[2].first == 101);
    CHECK(index.model_rebuild_count_for_testing() == 1);
}

void test_bulk_load_empty() {
    PGMIndex index;
    index.insert(10, "ten");
    const auto rebuilds_before = index.model_rebuild_count_for_testing();

    index.bulk_load({});

    CHECK(index.size() == 0);
    CHECK(index.segments().empty());
    CHECK(index.model_rebuild_count_for_testing() == rebuilds_before + 1);
}

void test_bulk_load_sorted_and_random_input() {
    PGMIndex sorted_index(0);
    sorted_index.bulk_load({{10, "ten"}, {20, "twenty"}, {30, "thirty"}});
    CHECK(sorted_index.size() == 3);
    CHECK(sorted_index.find(10).value() == "ten");
    CHECK(sorted_index.find(20).value() == "twenty");
    CHECK(sorted_index.find(30).value() == "thirty");

    PGMIndex random_index(0);
    random_index.bulk_load({{30, "thirty"}, {10, "ten"}, {20, "twenty"}});
    CHECK(random_index.size() == 3);
    const auto sorted_entries = std::vector<Index::Entry>{
        {10, "ten"}, {20, "twenty"}, {30, "thirty"}};
    CHECK(random_index.range(10, 30) == sorted_entries);
}

void test_bulk_load_duplicate_resolution_matches_insert() {
    PGMIndex bulk_index(0);
    bulk_index.bulk_load({{20, "first"}, {10, "ten"}, {20, "second"},
                          {20, "last"}});

    PGMIndex insert_index(0);
    insert_index.insert(20, "first");
    insert_index.insert(10, "ten");
    insert_index.insert(20, "second");
    insert_index.insert(20, "last");

    CHECK(bulk_index.size() == 2);
    CHECK(bulk_index.find(20).value() == "last");
    CHECK(bulk_index.find(10).value() == "ten");
    CHECK(bulk_index.range(10, 20) == insert_index.range(10, 20));
}

void test_bulk_load_rebuilds_once_and_supports_mutations() {
    PGMIndex index(0);
    const std::vector<Index::Entry> entries = {
        {0, "zero"}, {1, "one"}, {2, "two"}, {100, "one hundred"},
        {101, "one hundred one"}, {102, "one hundred two"}};

    index.bulk_load(entries);
    CHECK(index.model_rebuild_count_for_testing() == 1);
    CHECK(index.segments().size() == 2);
    CHECK(index.size() == entries.size());
    CHECK(index.find(101).value() == "one hundred one");
    CHECK(index.model_rebuild_count_for_testing() == 1);

    const auto expected_range = std::vector<Index::Entry>{
        {1, "one"}, {2, "two"}, {100, "one hundred"}};
    CHECK(index.range(1, 100) == expected_range);

    CHECK(index.erase(1));
    index.insert(50, "fifty");
    CHECK(!index.find(1).has_value());
    CHECK(index.find(50).value() == "fifty");
    CHECK(index.size() == entries.size());
}

void test_deferred_rebuild_preserves_all_values() {
    PGMIndex index(0);
    for (int key = 0; key < 10; ++key) {
        index.insert(key, "value-" + std::to_string(key));
    }

    CHECK(index.model_rebuild_count_for_testing() == 0);
    for (int key = 0; key < 10; ++key) {
        CHECK(index.find(key).value() == "value-" + std::to_string(key));
    }
    CHECK(index.model_rebuild_count_for_testing() == 1);

    for (int key = 0; key < 5; ++key) {
        CHECK(index.erase(key));
    }
    CHECK(index.model_rebuild_count_for_testing() == 1);
    CHECK(index.size() == 5);
    CHECK(!index.find(0).has_value());
    CHECK(index.model_rebuild_count_for_testing() == 2);
    for (int key = 5; key < 10; ++key) {
        CHECK(index.find(key).value() == "value-" + std::to_string(key));
    }
}

void test_diagnostic_metrics_are_safe_for_empty_model() {
    PGMIndex index(64);
    CHECK(index.segment_count() == 0);
    CHECK(index.average_prediction_error() == 0.0);
    CHECK(index.max_prediction_error() == 0.0);
    CHECK(index.model_memory_bytes() == 0);
}

int main() {
    test_pgm_index_construction();
    test_piecewise_linear_segment_structure();
    test_empty_model();
    test_single_entry_model();
    test_sequential_model_metadata();
    test_non_uniform_keys_create_multiple_segments();
    test_predictions_stay_within_error_bound();
    test_duplicate_keys_are_removed();
    test_empty_and_single_entry_search();
    test_boundary_and_missing_key_searches();
    test_search_across_multiple_segments();
    test_bounded_error_correction();
    test_insert_keeps_entries_sorted_and_rebuilds_model();
    test_insert_updates_without_increasing_size();
    test_insert_rebuilds_multiple_segments();
    test_erase_empty_and_missing_key();
    test_erase_boundaries_and_middle();
    test_erase_multiple_segments_and_all_keys();
    test_range_queries();
    test_range_after_insert_and_erase();
    test_bulk_load_empty();
    test_bulk_load_sorted_and_random_input();
    test_bulk_load_duplicate_resolution_matches_insert();
    test_bulk_load_rebuilds_once_and_supports_mutations();
    test_deferred_rebuild_preserves_all_values();
    test_diagnostic_metrics_are_safe_for_empty_model();
    return 0;
}
