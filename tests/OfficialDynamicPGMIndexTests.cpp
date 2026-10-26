#include "TestCheck.h"
#include "../src/index/OfficialDynamicPGMIndex.h"
#include "../src/index/PGMIndex.h"
#include "../src/storage/StorageEngine.h"

#include <array>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {
constexpr int minimum = std::numeric_limits<int>::min();
constexpr int maximum = std::numeric_limits<int>::max();
using Reference = std::map<int, std::string>;

std::vector<Index::Entry> reference_range(const Reference& reference, int lower, int upper) {
    std::vector<Index::Entry> result;
    if (lower > upper) return result;
    for (auto it = reference.lower_bound(lower); it != reference.end() && it->first <= upper; ++it)
        result.push_back(*it);
    return result;
}

std::optional<std::string> reference_find(const Reference& reference, int key) {
    const auto found = reference.find(key);
    if (found == reference.end()) return std::nullopt;
    return found->second;
}

void check_contents(const Index& index, const Reference& reference) {
    CHECK(index.size() == reference.size());
    CHECK(index.range(minimum, maximum) == reference_range(reference, minimum, maximum));
    CHECK(index.range(maximum, minimum).empty());
    for (const auto& [key, value] : reference) CHECK(index.find(key) == std::optional<std::string>(value));
}

void test_point_range_and_value_contract() {
    OfficialDynamicPGMIndex index;
    Reference reference;
    CHECK(index.size() == 0);
    CHECK(!index.find(0));
    CHECK(!index.erase(0));
    CHECK(index.range(minimum, maximum).empty());
    CHECK(index.range(1, -1).empty());

    for (int key : {minimum, minimum + 1, -1000000000, -102, -101, -100,
                    -1, 0, 1, 100, 101, 102, 1000000000, maximum - 1, maximum}) {
        const auto value = "original-" + std::to_string(key);
        index.insert(key, value);
        reference[key] = value;
    }
    check_contents(index, reference);
    CHECK(!index.find(999));
    CHECK(!index.erase(999));
    CHECK(index.range(-102, -100) == reference_range(reference, -102, -100));
    CHECK(index.range(2, 99).empty());
    CHECK(index.range(minimum, minimum) == reference_range(reference, minimum, minimum));
    CHECK(index.range(maximum, maximum) == reference_range(reference, maximum, maximum));

    std::string input("a\0b", 3);
    index.insert(0, input);
    reference[0] = input;
    input[0] = 'z';
    auto output = index.find(0).value();
    output[0] = 'x';
    auto range_copy = index.range(0, 0);
    range_copy[0].second[0] = 'y';
    CHECK(index.find(0).value() == std::string("a\0b", 3));
    index.insert(1, "");
    reference[1] = "";
    CHECK(index.find(1).has_value() && index.find(1)->empty());
    for (int update = 0; update < 24; ++update) {
        const auto value = std::to_string(update) + std::string(80, 'v');
        index.insert(maximum, value);
        reference[maximum] = value;
    }
    CHECK(index.erase(minimum));
    reference.erase(minimum);
    CHECK(!index.erase(minimum));
    CHECK(!index.find(minimum));
    index.insert(minimum, "reinserted");
    reference[minimum] = "reinserted";
    check_contents(index, reference);
}

void test_modelled_levels_and_tombstones() {
    OfficialDynamicPGMIndex index;
    Reference reference;
    index.insert(minimum, "minimum"); reference[minimum] = "minimum";
    index.insert(maximum, "maximum"); reference[maximum] = "maximum";
    std::vector<int> keys;
    // Exceeds upstream's 585-entry buffer: the adapter's level-4 configuration
    // constructs a real PGM model rather than testing only the sorted buffer.
    for (int item = 0; item < 640; ++item) {
        const int key = item % 2 == 0 ? -(item * 97 + 1) : item * 101 + 7;
        keys.push_back(key);
        const auto value = "sparse-" + std::to_string(item);
        index.insert(key, value); reference[key] = value;
    }
    check_contents(index, reference);
    for (std::size_t item = 0; item < keys.size(); ++item) {
        const int key = keys[item];
        if (item % 3 == 0) {
            CHECK(index.erase(key)); reference.erase(key);
            CHECK(!index.erase(key));
        } else if (item % 4 == 0) {
            index.insert(key, "repeated-update"); reference[key] = "repeated-update";
        }
    }
    check_contents(index, reference);
    CHECK(index.range(-2000, 2000) == reference_range(reference, -2000, 2000));
    const auto remaining = reference_range(reference, minimum, maximum);
    for (const auto& [key, value] : remaining) CHECK(index.erase(key));
    reference.clear();
    check_contents(index, reference);
    CHECK(!index.erase(maximum));
    index.insert(maximum, "after-empty"); reference[maximum] = "after-empty";
    index.insert(minimum, "after-empty-min"); reference[minimum] = "after-empty-min";
    check_contents(index, reference);
}

enum class Kind { Put, Get, Erase, Range };
struct Operation { Kind kind; int key; int upper; std::string value; };

std::vector<Operation> mixed_trace() {
    const std::array<int, 19> keys{{minimum, minimum + 1, -1000000000, -102, -101,
        -100, -2, -1, 0, 1, 2, 100, 101, 102, 103, 1000000, 1000000000,
        maximum - 1, maximum}};
    std::vector<Operation> trace;
    for (int key : keys) trace.push_back({Kind::Put, key, key, "seed-" + std::to_string(key)});
    std::mt19937 random(2026);
    for (int step = 0; step < 512; ++step) {
        const auto kind = static_cast<Kind>(random() % 4);
        const int key = keys[random() % keys.size()];
        const int upper = keys[random() % keys.size()];
        const auto value = step % 11 == 0 ? std::string{} : step % 7 == 0
            ? std::string("v\0x", 3) : "step-" + std::to_string(step);
        trace.push_back({kind, key, upper, value});
    }
    return trace;
}

void test_differential_mixed_trace() {
    PGMIndex inspired;
    OfficialDynamicPGMIndex official;
    const std::array<Index*, 2> indexes{{&inspired, &official}};
    Reference reference;
    const auto trace = mixed_trace(); // Generate once; both see identical operations.
    for (const auto& operation : trace) {
        switch (operation.kind) {
        case Kind::Put:
            reference[operation.key] = operation.value;
            for (auto* index : indexes) {
                index->insert(operation.key, operation.value);
                CHECK(index->find(operation.key) == reference_find(reference, operation.key));
            }
            break;
        case Kind::Get:
            for (auto* index : indexes)
                CHECK(index->find(operation.key) == reference_find(reference, operation.key));
            break;
        case Kind::Erase: {
            const bool existed = reference.erase(operation.key) != 0;
            for (auto* index : indexes) CHECK(index->erase(operation.key) == existed);
            break;
        }
        case Kind::Range:
            for (auto* index : indexes)
                CHECK(index->range(operation.key, operation.upper) ==
                      reference_range(reference, operation.key, operation.upper));
            break;
        }
        for (auto* index : indexes) CHECK(index->size() == reference.size());
    }
    for (auto* index : indexes) check_contents(*index, reference);
}

void test_storage_engine_injection() {
    {
        auto supplied = std::make_unique<OfficialDynamicPGMIndex>();
        StorageEngine storage(std::move(supplied));
        CHECK(!supplied);
        CHECK(!storage.get(7));
        CHECK(!storage.remove(7));
        storage.put(7, "initial");
        CHECK(storage.get(7).value() == "initial");
        storage.put(7, std::string("updated\0value", 13));
        CHECK(storage.get(7).value() == std::string("updated\0value", 13));
        storage.put(minimum, "minimum");
        storage.put(maximum, "maximum");
        CHECK(storage.get(minimum).value() == "minimum");
        CHECK(storage.get(maximum).value() == "maximum");
        CHECK(storage.remove(7));
        CHECK(!storage.remove(7));
        CHECK(!storage.get(7));
    } // Destruction through Index, owned by the unchanged StorageEngine.
    OfficialDynamicPGMIndex independent;
    CHECK(independent.size() == 0 && !independent.find(minimum));
}
} // namespace

int main() {
    test_point_range_and_value_contract();
    test_modelled_levels_and_tombstones();
    test_differential_mixed_trace();
    test_storage_engine_injection();
}
