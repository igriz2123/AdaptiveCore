#include "TestCheck.h"
#include "../src/index/BPlusTree.h"
#include "../src/index/HashIndex.h"
#include "../src/index/PGMIndex.h"
#include "../src/adaptive/AdaptiveIndex.h"
#include "../src/migration/OnlineAdaptiveIndex.h"

#include <limits>
#include <map>
#include <random>

std::vector<Index::Entry> reference_range(const std::map<int, std::string>& data,
                                         int lower, int upper) {
    std::vector<Index::Entry> result;
    if (lower > upper) return result;
    for (auto it = data.lower_bound(lower); it != data.end() && it->first <= upper; ++it)
        result.push_back(*it);
    return result;
}
void check_contract(Index& index, unsigned seed) {
    std::map<int, std::string> reference;
    std::mt19937 random(seed);
    const int low = std::numeric_limits<int>::min();
    const int high = std::numeric_limits<int>::max();
    for (int key : {low, high, -1, 0, 1}) {
        index.insert(key, std::to_string(key));
        reference[key] = std::to_string(key);
    }
    for (std::size_t operation = 0; operation < 1500; ++operation) {
        const int key = operation % 41 == 0 ? low : operation % 43 == 0 ? high
            : static_cast<int>(random() % 129) - 64;
        switch (random() % 4) {
        case 0: {
            const auto value = "v-" + std::to_string(operation);
            index.insert(key, value);
            reference[key] = value;
            break;
        }
        case 1: {
            const bool expected = reference.erase(key) != 0;
            const bool actual = index.erase(key);
            CHECK(actual == expected);
            break;
        }
        case 2: {
            const auto actual = index.find(key);
            const auto existing = reference.find(key);
            CHECK(actual.has_value() == (existing != reference.end()));
            if (actual) CHECK(*actual == existing->second);
            break;
        }
        case 3: {
            const int upper = static_cast<int>(random() % 129) - 64;
            CHECK(index.range(key, upper) == reference_range(reference, key, upper));
            break;
        }
        }
        CHECK(index.size() == reference.size());
        if (operation % 31 == 0)
            CHECK(index.range(low, high) == reference_range(reference, low, high));
    }
    for (const auto& [key, value] : reference) {
        CHECK(index.find(key).value() == value);
        const bool erased = index.erase(key);
        CHECK(erased);
    }
    CHECK(index.size() == 0);
    CHECK(index.range(low, high).empty());
    CHECK(index.range(high, low).empty());
    index.insert(low, "reinserted");
    index.insert(low, "updated");
    CHECK(index.size() == 1);
    CHECK(index.find(low).value() == "updated");
}
int main() {
    for (unsigned seed : {1U, 2026U, 3030U}) {
        HashIndex hash;
        BPlusTree bplus(2);
        AdaptiveIndex adaptive(8, 0);
        OnlineAdaptiveIndex online;
        check_contract(hash, seed);
        check_contract(bplus, seed);
        check_contract(adaptive, seed);
        check_contract(online, seed);
        for (std::size_t epsilon : {0U, 1U, 32U}) {
            PGMIndex pgm(epsilon);
            check_contract(pgm, seed);
        }
    }
}
