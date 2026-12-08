#pragma once

enum class IndexChoice {
    Hash,
    BPlusTree,
    PGM,
    // Optional official backend; existing enum values and labels stay stable.
    OfficialDynamicPGM
};

const char* to_string(IndexChoice choice);
