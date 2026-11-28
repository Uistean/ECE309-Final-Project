// tests/final/test_final.cpp — YOUR TEST SUITE (spec §8).
//
// You need at least 20 tests. The 8 examples below are given and count:
//   Memory  (4): heap, lru, bst, ctx
//   Policy  (2): pol x2
//   Skills  (2): graph, index
// Write at least 12 more of your own, covering the list in spec §8.
// Name tests <area>_<what> with the areas heap, lru, bst, ctx, pol, graph,
// index, so the summary groups them.
//
//   ./build/test_final              run everything
//   ./build/test_final lru_         only tests whose names start with lru_
//   ./build/test_final =lru_evicts_least_recently_used    one test, exactly
//   ./build/test_final --list       list test names
//
// If a sanitizer error (ASan/UBSan) aborts the run, the tests after it do
// not run: rerun the failing test alone with =its_name and read the FIRST
// stack frame that is in your own file.
//
// CHECK_EQ(a, b) prints both values when it fails (vectors too), so prefer
// it over CHECK(a == b).
//
// Helpers you can use (tests/test_helpers.h): TempDir, write_text,
// write_skill, FixedPolicy, ScriptedConfirmer, LinesInput, StringOutput,
// parse_ok, args1. ManualClock is in policy/policy.h.

#include "../mini_test.h"
#include "../test_helpers.h"

#include "memory/context_builder.h"
#include "memory/memory_index.h"
#include "memory/memory_store.h"
#include "policy/policies.h"
#include "policy/policy_chain.h"
#include "skills/dep_graph.h"
#include "skills/skill_catalog.h"
#include "skills/skill_index.h"
#include "util/lru_cache.h"
#include "util/min_heap.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// =========================================================================
// Memory — 4 examples
// =========================================================================

// Example 1 (heap): items come back smallest first, duplicates included.
TEST(heap_pops_in_order) {
    MinHeap<int> h;
    for (int x : {5, 1, 4, 1, 3}) h.push(x);
    CHECK_EQ(h.size(), std::size_t{5});
    CHECK_EQ(h.top(), 1);
    std::vector<int> got;
    while (!h.empty()) got.push_back(h.pop());
    CHECK_EQ(got, (std::vector<int>{1, 1, 3, 4, 5}));
}

// Example 2 (lru): the least recently USED entry is evicted, and get()
// counts as a use.
TEST(lru_evicts_least_recently_used) {
    LruCache<std::string, int> c(2);
    c.put("a", 1);
    c.put("b", 2);
    REQUIRE(c.get("a") != nullptr);   // "a" is now the most recent
    c.put("c", 3);                    // full: "b" must go
    CHECK(c.contains("a"));
    CHECK(!c.contains("b"));
    CHECK_EQ(c.keys_mru_to_lru(), (std::vector<std::string>{"c", "a"}));
    CHECK_EQ(c.stats().evictions, std::size_t{1});
}

// Example 3 (bst): removing a node with two children keeps the tree sorted,
// keeps every other record, and lowers size() by exactly one.
TEST(bst_remove_two_children) {
    MemoryIndex t;
    for (std::uint64_t id : {50, 30, 70, 60, 80}) REQUIRE(t.insert(MemoryRecord{id, "m" + std::to_string(id)}));
    REQUIRE(t.remove(70));
    std::vector<std::uint64_t> ids;
    t.for_each_in_order([&](const MemoryRecord& r) { ids.push_back(r.id); });
    CHECK_EQ(ids, (std::vector<std::uint64_t>{30, 50, 60, 80}));
    CHECK(t.find(70) == nullptr);
    REQUIRE(t.find(80) != nullptr);
    CHECK_EQ(t.find(80)->text, std::string("m80"));
    CHECK_EQ(t.size(), std::size_t{4});
}

// Example 4 (ctx): the worked example in spec §4.4.
TEST(ctx_spec_example) {
    std::vector<ContextItem> items{
        {Role::System, 10, false},     // 0  protected
        {Role::User, 10, false},       // 1
        {Role::Assistant, 10, false},  // 2  dropped 3rd (oldest assistant)
        {Role::Tool, 10, false},       // 3  dropped 1st
        {Role::Assistant, 10, false},  // 4
        {Role::Tool, 10, false},       // 5  dropped 2nd
        {Role::User, 10, false},       // 6  recent: protected
        {Role::Assistant, 10, false}}; // 7  recent: protected
    ContextPlan p = select_context(items, 50, 2);
    CHECK_EQ(p.keep, (std::vector<std::size_t>{0, 1, 4, 6, 7}));
    CHECK_EQ(p.total_tokens, std::size_t{50});
    CHECK(!p.over_budget);
}

// =========================================================================
// Policy — 2 examples
// =========================================================================

// Example 5 (pol): the sliding window. A request exactly `window` seconds
// after an allowed one no longer counts it.
TEST(pol_rate_limit_window_boundary) {
    ManualClock clock(100);
    RateLimitPolicy p(2, 10.0, clock);   // at most 2 per 10 s
    CommandRequest req;
    req.program = "ls";
    CHECK(p.evaluate(req).kind == Decision::Kind::Allow);   // t = 100
    clock.advance(1);
    CHECK(p.evaluate(req).kind == Decision::Kind::Allow);   // t = 101
    clock.advance(1);
    CHECK(p.evaluate(req).kind == Decision::Kind::Deny);    // t = 102: two in the window
    clock.advance(8);
    CHECK(p.evaluate(req).kind == Decision::Kind::Allow);   // t = 110: 100 has left (110 - 100 = 10)
    CHECK(p.tracked() <= 2u);
}

// Example 6 (pol): first Deny wins and later policies are not asked; with no
// Deny, the FIRST Ask is returned unchanged.
TEST(pol_chain_first_deny_stops_first_ask_wins) {
    auto ask1 = std::make_unique<FixedPolicy>(Decision::Kind::Ask, "ask1");
    auto ask2 = std::make_unique<FixedPolicy>(Decision::Kind::Ask, "ask2");
    PolicyChain chain;
    REQUIRE(chain.add(std::make_unique<FixedPolicy>(Decision::Kind::Allow, "ok")));
    REQUIRE(chain.add(std::move(ask1)));
    REQUIRE(chain.add(std::move(ask2)));
    CommandRequest req;
    req.program = "git";
    Decision d = chain.evaluate(req);
    CHECK(d.kind == Decision::Kind::Ask);
    CHECK_EQ(d.policy, std::string("ask1"));

    auto deny = std::make_unique<FixedPolicy>(Decision::Kind::Deny, "no");
    auto after = std::make_unique<FixedPolicy>(Decision::Kind::Allow, "after");
    FixedPolicy* after_ptr = after.get();   // still valid: the chain owns it now
    REQUIRE(chain.add(std::move(deny)));
    REQUIRE(chain.add(std::move(after)));
    d = chain.evaluate(req);
    CHECK(d.kind == Decision::Kind::Deny);
    CHECK_EQ(d.policy, std::string("no"));
    CHECK_EQ(after_ptr->calls, 0);     // never evaluated: the chain stopped at the Deny
}

// =========================================================================
// Skills — 2 examples
// =========================================================================

// Example 7 (graph): post-order load order, and a cycle message that lists
// only the nodes still on the DFS path (b is already finished).
TEST(graph_order_and_cycle_message) {
    DepGraph g;
    for (const char* n : {"a", "b", "c", "d"}) g.add_node(n);
    g.add_edge("a", "b");   // a requires b
    g.add_edge("a", "c");
    g.add_edge("b", "d");
    g.add_edge("c", "d");   // diamond: d is reached twice, but it is not a cycle
    std::vector<std::string> order;
    std::string error;
    REQUIRE(g.order_from("a", &order, &error));
    CHECK_EQ(order, (std::vector<std::string>{"d", "b", "c", "a"}));

    g.add_edge("c", "a");   // now a -> c -> a is a cycle
    CHECK(!g.order_from("a", &order, &error));
    CHECK_EQ(error, std::string("cycle: a -> c -> a"));
}

// Example 8 (index): rank by number of distinct query words; ties go to the
// smaller doc id.
TEST(index_ranking_and_ties) {
    SkillIndex ix;
    ix.add(0, "format numbers");
    ix.add(1, "csv report with table and numbers");
    ix.add(2, "table format");
    ix.add(3, "unrelated");
    CHECK_EQ(ix.search("csv table numbers", 10), (std::vector<std::size_t>{1, 0, 2}));
    CHECK_EQ(ix.search("format table", 1), (std::vector<std::size_t>{2}));
    REQUIRE(ix.postings("numbers") != nullptr);
    CHECK_EQ(*ix.postings("numbers"), (std::vector<std::size_t>{0, 1}));
}

// =========================================================================
// Your tests (at least 12 more). Spec §8 lists what they must cover.
// =========================================================================

//9
TEST(heap_edges_and_exceptions) {
    MinHeap<int> h;
    bool threw = false;
    try {
        (void)h.top();
    } catch (const std::out_of_range&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        (void)h.pop();
    } catch (const std::out_of_range&) {
        threw = true;
    }
    CHECK(threw);

    std::vector<int> v{4, 9, 1, 7, 3};
    CHECK(top_k(v, 0).empty());
    CHECK_EQ(top_k(v, 10), (std::vector<int>{9, 7, 4, 3, 1}));
}


//10
TEST(heap_sort_agreement_and_bench_100k) {
    std::mt19937 rng(42);
    std::vector<int> big(100000);
    for (int& x : big) x = static_cast<int>(rng() % 50000);

    std::vector<int> sorted = big;
    auto t0 = std::chrono::steady_clock::now();

    std::vector<int> top10 = top_k(big, 10);
    auto t1 = std::chrono::steady_clock::now();

    std::sort(sorted.begin(), sorted.end(), std::greater<int>());
    auto t2 = std::chrono::steady_clock::now();

    sorted.resize(10);
    CHECK_EQ(top10, sorted);
    std::printf("top_k(k=10): %.3f ms  std::sort: %.3f ms\n",std::chrono::duration<double, std::milli>(t1 - t0).count(),std::chrono::duration<double, std::milli>(t2 - t1).count());
}
//11
TEST(heap_top_k_counts_comparisons) {
    std::mt19937 rng(42);
    std::vector<int> random(100000);


    for (int& x : random) x = static_cast<int>(rng());

    std::vector<int> ascending(100000);
    std::iota(ascending.begin(), ascending.end(), 0);

    long long calls = 0;
    auto counting_less = [&calls](int a, int b) {
        ++calls;
        return a < b;
    };

    calls = 0;
    (void)top_k(random, 10, counting_less);
    std::printf("random: %lld comparisons\n", calls);
    CHECK(calls < 1000000);

    calls = 0;
    (void)top_k(ascending, 10, counting_less);
    std::printf("ascending: %lld comparisons\n", calls);
    CHECK(calls < 1000000);
}

//12
TEST(lru_caps_updates_and_stats) {
    LruCache<int, int> zero(0);
    zero.put(1, 100);

    CHECK(zero.get(1) == nullptr);
    CHECK_EQ(zero.stats().misses, std::size_t{1});

    LruCache<int, int> one(1);
    one.put(1, 10);
    one.put(2, 20);

    CHECK(!one.contains(1) && one.contains(2));
    CHECK_EQ(one.stats().evictions, std::size_t{1});

    LruCache<std::string, int> c(2);
    c.put("a", 1);
    c.put("b", 2);
    c.put("a", 10);
    CHECK_EQ(c.stats().evictions, std::size_t{0});
    CHECK_EQ(c.keys_mru_to_lru(), (std::vector<std::string>{"a", "b"}));

    const int* p = c.get("a");
    REQUIRE(p != nullptr);
    CHECK_EQ(*p, 10);
    CHECK(c.get("z") == nullptr);
    CHECK_EQ(c.stats().hits, std::size_t{1});
    CHECK_EQ(c.stats().misses, std::size_t{1});
}

//13
TEST(lru_erase_head_middle_tail) {
    LruCache<int, int> c(4);
    for (int k = 1; k <= 4; ++k) c.put(k, k);
    CHECK(c.erase(4));
    CHECK_EQ(c.keys_mru_to_lru(), (std::vector<int>{3, 2, 1}));
    CHECK(c.erase(2));
    CHECK_EQ(c.keys_mru_to_lru(), (std::vector<int>{3, 1}));
    CHECK(c.erase(1));
    CHECK_EQ(c.keys_mru_to_lru(), (std::vector<int>{3}));
}
//14
TEST(bst_remove_cases_and_duplicates) {
    MemoryIndex t;
    for (std::uint64_t id : {50, 30, 70, 20, 40, 60, 80, 65}) REQUIRE(t.insert(MemoryRecord{id, "m"}));
    CHECK(!t.insert(MemoryRecord{30, "other"}));

    REQUIRE(t.remove(20));
    REQUIRE(t.remove(60));
    REQUIRE(t.remove(50));

    CHECK(t.find(50) == nullptr && t.find(65) != nullptr);

    std::vector<std::uint64_t> ids;
    t.for_each_in_order([&](const MemoryRecord& r) { ids.push_back(r.id); });

    CHECK_EQ(ids, (std::vector<std::uint64_t>{30, 40, 65, 70, 80}));
}
//15
TEST(bst_height_by_hand_and_bench) {
    MemoryIndex t;
    for (std::uint64_t id : {50, 30, 70, 20}) REQUIRE(t.insert(MemoryRecord{id, "m"}));
    CHECK_EQ(t.height(), std::size_t{3});

    MemoryIndex sequential, shuffled;
    std::vector<std::uint64_t> ids(1000);
    std::iota(ids.begin(), ids.end(), std::uint64_t{1});
    for (std::uint64_t id : ids) REQUIRE(sequential.insert(MemoryRecord{id, "m"}));

    std::shuffle(ids.begin(), ids.end(), std::mt19937{2024});
    for (std::uint64_t id : ids) REQUIRE(shuffled.insert(MemoryRecord{id, "m"}));

    std::printf("height 1..1000 in order: %zu  shuffled: %zu\n", sequential.height(), shuffled.height());
    CHECK_EQ(sequential.height(), std::size_t{1000});
    CHECK(shuffled.height() < 60u);
}
//16
TEST(ctx_protected_drop_order_and_over_budget) {
    std::vector<ContextItem> items{
        {Role::System, 10, false},
        {Role::Tool, 10, true},
        {Role::User, 10, false},
        {Role::Tool, 10, false},
        {Role::Assistant, 10, false},
        {Role::User, 10, false}};

    ContextPlan p = select_context(items, 40, 2);
    CHECK_EQ(p.keep, (std::vector<std::size_t>{0, 1, 4, 5}));
    CHECK(!p.over_budget);

    p = select_context(items, 30, 2);
    CHECK_EQ(p.keep, (std::vector<std::size_t>{0, 1, 4, 5}));
    CHECK(p.over_budget);
}
//17
TEST(pol_each_policy_allow_deny_ask) {
    CommandRequest ls{"ls", {}, "1"};
    CommandRequest rm{"rm", {"-rf", "/"}, "2"};
    CommandRequest git{"git", {"status"}, "3"};

    AllowlistPolicy allow({"ls", "git"});
    CHECK(allow.evaluate(ls).kind == Decision::Kind::Allow);
    CHECK(allow.evaluate(rm).kind == Decision::Kind::Deny);

    ArgumentPatternPolicy patterns({";", "rm -rf"});
    CHECK(patterns.evaluate(ls).kind == Decision::Kind::Allow);
    CHECK(patterns.evaluate(rm).kind == Decision::Kind::Deny);

    ConfirmPolicy confirm({"git"});
    CHECK(confirm.evaluate(git).kind == Decision::Kind::Ask);
    CHECK(confirm.evaluate(ls).kind == Decision::Kind::Allow);

    ManualClock clock(0);
    RateLimitPolicy none(0, 10.0, clock);
    CHECK(none.evaluate(ls).kind == Decision::Kind::Deny);
}

//18
TEST(pol_nested_and_empty_chains) {
    CommandRequest req{"ls", {}, "1"};

    PolicyChain empty;
    CHECK(empty.evaluate(req).kind == Decision::Kind::Deny);

    auto inner = std::make_unique<PolicyChain>();
    REQUIRE(inner->add(std::make_unique<FixedPolicy>(Decision::Kind::Deny, "leaf_no")));
    auto later = std::make_unique<FixedPolicy>(Decision::Kind::Allow, "later");
    FixedPolicy* later_ptr = later.get();

    PolicyChain outer;
    REQUIRE(outer.add(std::move(inner)));
    REQUIRE(outer.add(std::move(later)));
    Decision d = outer.evaluate(req);
    CHECK(d.kind == Decision::Kind::Deny);
    CHECK_EQ(d.policy, std::string("leaf_no"));
    CHECK_EQ(later_ptr->calls, 0);
}
//19
TEST(graph_chain_cycles_and_missing) {
    std::vector<std::string> order;
    std::string error;

    DepGraph chain;
    for (const char* n : {"a", "b", "c"}) chain.add_node(n);
    chain.add_edge("a", "b");
    chain.add_edge("b", "c");
    REQUIRE(chain.order_from("a", &order, &error));
    CHECK_EQ(order, (std::vector<std::string>{"c", "b", "a"}));

    DepGraph self;
    self.add_node("a");
    self.add_edge("a", "a");
    CHECK(!self.order_from("a", &order, &error));
    CHECK_EQ(error, std::string("cycle: a -> a"));

    DepGraph three;  // a three-node cycle
    for (const char* n : {"a", "b", "c"}) three.add_node(n);
    three.add_edge("a", "b");
    three.add_edge("b", "c");
    three.add_edge("c", "a");
    CHECK(!three.order_from("a", &order, &error));
    CHECK_EQ(error, std::string("cycle: a -> b -> c -> a"));

    DepGraph tail;
    for (const char* n : {"a", "b", "c"}) tail.add_node(n);
    tail.add_edge("a", "b");
    tail.add_edge("b", "c");
    tail.add_edge("c", "b");
    CHECK(!tail.order_from("a", &order, &error));
    CHECK_EQ(error, std::string("cycle: b -> c -> b"));

    DepGraph miss;
    miss.add_node("a");
    miss.add_edge("a", "gone");
    CHECK(!miss.order_from("a", &order, &error));
    CHECK_EQ(error, std::string("missing: gone (required by a)"));
}
//20
TEST(graph_dependents_order) {
    DepGraph g;
    for (const char* n : {"base", "zeta", "alpha", "mid", "top"}) g.add_node(n);
    g.add_edge("zeta", "base");
    g.add_edge("alpha", "base");
    g.add_edge("mid", "zeta");
    g.add_edge("top", "mid");
    CHECK_EQ(g.dependents("base"), (std::vector<std::string>{"alpha", "zeta", "mid", "top"}));
}
//21
TEST(index_postings_and_timing_bench) {
    SkillIndex ix;
    ix.add(0, "csv csv CSV table");
    ix.add(1, "table");
    REQUIRE(ix.postings("csv") != nullptr);
    CHECK_EQ(*ix.postings("csv"), (std::vector<std::size_t>{0}));
    CHECK_EQ(*ix.postings("table"), (std::vector<std::size_t>{0, 1}));

    std::mt19937 rng(7);
    for (std::size_t n : {100u, 1000u, 5000u}) {
        std::vector<std::string> docs(n);
        SkillIndex bench_ix;
        for (std::size_t i = 0; i < n; ++i) {
            for (int w = 0; w < 15; ++w) docs[i] += "w" + std::to_string(rng() % 200) + " ";
            bench_ix.add(i, docs[i]);
        }

        const std::string q = "w1 w2 w3";
        constexpr int runs = 50;
        auto t0 = std::chrono::steady_clock::now();
        for (int r = 0; r < runs; ++r) (void)bench_ix.search(q, 5);
        auto t1 = std::chrono::steady_clock::now();
        for (int r = 0; r < runs; ++r) (void)linear_search(docs, q, 5);
        auto t2 = std::chrono::steady_clock::now();

        CHECK_EQ(bench_ix.search(q, 5), linear_search(docs, q, 5));
        std::printf("N=%-4zu  index=%.4f ms  linear=%.4f ms\n", n,
                    std::chrono::duration<double, std::milli>(t1 - t0).count() / runs,
                    std::chrono::duration<double, std::milli>(t2 - t1).count() / runs);
    }
}

int main(int argc, char** argv) { return mt::run_all(argc, argv); }
