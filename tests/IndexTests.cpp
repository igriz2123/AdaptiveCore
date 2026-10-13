#include "../src/index/BPlusTree.h"
#include "../src/index/HashIndex.h"
#include "../src/storage/StorageEngine.h"

#include "TestCheck.h"
#include <stdexcept>

void test_b_plus_tree_initial_state() {
    BPlusTree default_tree;
    BPlusTree configured_tree(8);

    CHECK(default_tree.size() == 0);
    CHECK(default_tree.max_keys_per_node() == 4);
    CHECK(configured_tree.size() == 0);
    CHECK(configured_tree.max_keys_per_node() == 8);
}

void test_b_plus_tree_search() {
    BPlusTree empty_tree;
    CHECK(!empty_tree.find(10).has_value());

    BPlusTree leaf_tree;
    leaf_tree.insert(20, "twenty");
    leaf_tree.insert(10, "ten");
    CHECK(leaf_tree.size() == 2);
    CHECK(leaf_tree.find(10).value() == "ten");
    CHECK(!leaf_tree.find(15).has_value());

    BPlusTree internal_tree;
    internal_tree.initialize_for_testing(
        {20}, {{{10, "ten"}}, {{20, "twenty"}, {30, "thirty"}}});
    CHECK(internal_tree.find(10).value() == "ten");
    CHECK(internal_tree.find(30).value() == "thirty");
    CHECK(!internal_tree.find(15).has_value());
    CHECK(!internal_tree.find(40).has_value());
}

void test_b_plus_tree_insert_updates_and_counts() {
    BPlusTree tree(4);

    tree.insert(30, "thirty");
    tree.insert(10, "ten");
    tree.insert(20, "twenty");
    CHECK(tree.size() == 3);
    CHECK(tree.find(10).value() == "ten");
    CHECK(tree.find(20).value() == "twenty");
    CHECK(tree.find(30).value() == "thirty");

    tree.insert(20, "updated");
    CHECK(tree.size() == 3);
    CHECK(tree.find(20).value() == "updated");
}

void test_b_plus_tree_root_leaf_split() {
    BPlusTree tree(3);

    tree.insert(30, "thirty");
    tree.insert(10, "ten");
    tree.insert(20, "twenty");
    tree.insert(40, "forty");

    const auto leaves = tree.leaf_chain_for_testing();
    CHECK(leaves.size() == 2);
    CHECK(leaves[0].size() == 2);
    CHECK(leaves[0][0].first == 10);
    CHECK(leaves[0][1].first == 20);
    CHECK(leaves[1].size() == 2);
    CHECK(leaves[1][0].first == 30);
    CHECK(leaves[1][1].first == 40);
    CHECK(tree.size() == 4);
    CHECK(tree.find(10).value() == "ten");
    CHECK(tree.find(20).value() == "twenty");
    CHECK(tree.find(30).value() == "thirty");
    CHECK(tree.find(40).value() == "forty");
}

void test_b_plus_tree_non_root_leaf_split() {
    BPlusTree tree(3);
    tree.initialize_for_testing({30}, {{{10, "ten"}, {20, "twenty"}, {25, "twenty-five"}},
                                      {{30, "thirty"}}});

    tree.insert(15, "fifteen");
    const auto leaves = tree.leaf_chain_for_testing();
    CHECK(leaves.size() == 3);
    CHECK(leaves[0][0].first == 10);
    CHECK(leaves[0][1].first == 15);
    CHECK(leaves[1][0].first == 20);
    CHECK(leaves[1][1].first == 25);
    CHECK(leaves[2][0].first == 30);
    CHECK(tree.size() == 5);
    CHECK(tree.find(15).value() == "fifteen");
    CHECK(tree.find(25).value() == "twenty-five");
}

void test_b_plus_tree_duplicate_update_does_not_split() {
    BPlusTree tree(2);
    tree.insert(10, "ten");
    tree.insert(20, "twenty");
    tree.insert(20, "updated");

    const auto leaves = tree.leaf_chain_for_testing();
    CHECK(leaves.size() == 1);
    CHECK(tree.size() == 2);
    CHECK(tree.find(20).value() == "updated");
}

void test_b_plus_tree_root_internal_split() {
    BPlusTree tree(2);
    tree.initialize_for_testing(
        {20, 40}, {{{10, "ten"}, {15, "fifteen"}},
                   {{20, "twenty"}, {25, "twenty-five"}},
                   {{40, "forty"}, {45, "forty-five"}}});

    tree.insert(12, "twelve");

    CHECK(tree.size() == 7);
    CHECK(tree.find(12).value() == "twelve");
    CHECK(tree.find(45).value() == "forty-five");
    CHECK(tree.validate_structure_for_testing());
}

void test_b_plus_tree_recursive_internal_splits() {
    BPlusTree tree(2);

    for (int key = 1; key <= 24; ++key) {
        tree.insert(key, std::to_string(key));
    }

    CHECK(tree.size() == 24);
    CHECK(tree.validate_structure_for_testing());

    const auto leaves = tree.leaf_chain_for_testing();
    CHECK(leaves.size() > 4);
    int expected_key = 1;
    for (const auto& leaf : leaves) {
        for (const auto& entry : leaf) {
            CHECK(entry.first == expected_key);
            CHECK(entry.second == std::to_string(expected_key));
            CHECK(tree.find(expected_key).value() == entry.second);
            ++expected_key;
        }
    }
    CHECK(expected_key == 25);
}

void test_b_plus_tree_range_queries() {
    BPlusTree single_leaf_tree(4);
    single_leaf_tree.insert(30, "thirty");
    single_leaf_tree.insert(10, "ten");
    single_leaf_tree.insert(20, "twenty");

    const auto inside_one_leaf = single_leaf_tree.range(15, 25);
    CHECK(inside_one_leaf.size() == 1);
    CHECK(inside_one_leaf[0].first == 20);

    BPlusTree multi_leaf_tree(3);
    multi_leaf_tree.insert(40, "forty");
    multi_leaf_tree.insert(10, "ten");
    multi_leaf_tree.insert(30, "thirty");
    multi_leaf_tree.insert(20, "twenty");
    multi_leaf_tree.insert(50, "fifty");

    const auto spanning_leaves = multi_leaf_tree.range(15, 45);
    CHECK(spanning_leaves.size() == 3);
    CHECK(spanning_leaves[0].first == 20);
    CHECK(spanning_leaves[1].first == 30);
    CHECK(spanning_leaves[2].first == 40);
    CHECK(spanning_leaves[0].first < spanning_leaves[1].first);
    CHECK(spanning_leaves[1].first < spanning_leaves[2].first);

    const auto exact_boundaries = multi_leaf_tree.range(20, 40);
    CHECK(exact_boundaries.size() == 3);
    CHECK(exact_boundaries.front().first == 20);
    CHECK(exact_boundaries.back().first == 40);

    const auto missing_boundaries = multi_leaf_tree.range(21, 39);
    CHECK(missing_boundaries.size() == 1);
    CHECK(missing_boundaries[0].first == 30);

    CHECK(multi_leaf_tree.range(100, 200).empty());
    CHECK(multi_leaf_tree.range(45, 15).empty());
}

void test_b_plus_tree_range_across_internal_levels() {
    BPlusTree tree(2);
    for (int key = 1; key <= 24; ++key) {
        tree.insert(key, std::to_string(key));
    }

    const auto results = tree.range(5, 20);
    CHECK(results.size() == 16);
    for (std::size_t index = 0; index < results.size(); ++index) {
        const int expected_key = static_cast<int>(index) + 5;
        CHECK(results[index].first == expected_key);
        CHECK(results[index].second == std::to_string(expected_key));
    }
}

void test_b_plus_tree_erase() {
    BPlusTree single_leaf_tree(4);
    single_leaf_tree.insert(10, "ten");
    single_leaf_tree.insert(20, "twenty");
    single_leaf_tree.insert(30, "thirty");

    CHECK(single_leaf_tree.erase(20));
    CHECK(single_leaf_tree.size() == 2);
    CHECK(!single_leaf_tree.find(20).has_value());
    const auto single_leaf_range = single_leaf_tree.range(10, 30);
    CHECK(single_leaf_range.size() == 2);
    CHECK(single_leaf_range[0].first == 10);
    CHECK(single_leaf_range[1].first == 30);

    CHECK(!single_leaf_tree.erase(20));
    CHECK(!single_leaf_tree.erase(25));
    CHECK(single_leaf_tree.size() == 2);

    BPlusTree multi_level_tree(2);
    for (int key = 1; key <= 24; ++key) {
        multi_level_tree.insert(key, std::to_string(key));
    }

    CHECK(multi_level_tree.erase(1));
    CHECK(multi_level_tree.erase(12));
    CHECK(multi_level_tree.erase(24));
    CHECK(multi_level_tree.size() == 21);
    CHECK(!multi_level_tree.find(1).has_value());
    CHECK(!multi_level_tree.find(12).has_value());
    CHECK(!multi_level_tree.find(24).has_value());
    CHECK(multi_level_tree.find(11).value() == "11");
    CHECK(multi_level_tree.find(13).value() == "13");

    const auto multi_level_range = multi_level_tree.range(1, 24);
    CHECK(multi_level_range.size() == 21);
    for (std::size_t index = 1; index < multi_level_range.size(); ++index) {
        CHECK(multi_level_range[index - 1].first <
               multi_level_range[index].first);
    }

    CHECK(multi_level_tree.erase(2));
    CHECK(multi_level_tree.erase(3));
    CHECK(multi_level_tree.erase(4));
    CHECK(multi_level_tree.size() == 18);
    CHECK(!multi_level_tree.erase(2));
}

void test_hash_index_point_operations() {
    HashIndex index;

    CHECK(index.size() == 0);
    CHECK(!index.find(10).has_value());
    CHECK(!index.erase(10));

    index.insert(10, "ten");
    index.insert(20, "twenty");
    index.insert(10, "updated");

    CHECK(index.size() == 2);
    CHECK(index.find(10).value() == "updated");
    CHECK(index.find(20).value() == "twenty");
    CHECK(index.erase(10));
    CHECK(!index.find(10).has_value());
    CHECK(!index.erase(10));
}

void test_hash_index_range_query() {
    HashIndex index;

    index.insert(30, "thirty");
    index.insert(10, "ten");
    index.insert(20, "twenty");
    index.insert(40, "forty");

    const auto entries = index.range(15, 35);
    CHECK(entries.size() == 2);
    CHECK(entries[0].first == 20);
    CHECK(entries[0].second == "twenty");
    CHECK(entries[1].first == 30);
    CHECK(entries[1].second == "thirty");
    CHECK(index.range(35, 15).empty());
}

void test_storage_engine_api() {
    StorageEngine storage;

    storage.put(1, "Akhil");
    storage.put(2, "AdaptiveCore");
    CHECK(storage.get(1).value() == "Akhil");
    CHECK(storage.get(2).value() == "AdaptiveCore");
    CHECK(!storage.get(3).has_value());
    CHECK(storage.remove(1));
    CHECK(!storage.get(1).has_value());
    CHECK(!storage.remove(1));
}

int main() {
    test_b_plus_tree_initial_state();
    test_b_plus_tree_search();
    test_b_plus_tree_insert_updates_and_counts();
    test_b_plus_tree_root_leaf_split();
    test_b_plus_tree_non_root_leaf_split();
    test_b_plus_tree_duplicate_update_does_not_split();
    test_b_plus_tree_root_internal_split();
    test_b_plus_tree_recursive_internal_splits();
    test_b_plus_tree_range_queries();
    test_b_plus_tree_range_across_internal_levels();
    test_b_plus_tree_erase();
    test_hash_index_point_operations();
    test_hash_index_range_query();
    test_storage_engine_api();
    return 0;
}