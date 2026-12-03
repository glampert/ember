// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: intrusive_list_tests.cpp
// Brief: IntrusiveList: order of every insertion and removal, one object in two lists, neighbours,
//        and validate() catching corrupted links.
// ================================================================================================

#include "ember/engine/containers/intrusive_list.hpp"
#include "ember/engine/test/test.hpp"

#include <span>

namespace ember::detail
{

// Reaches the links so a test can corrupt them on purpose.
struct IntrusiveListTestAccess
{
    static IntrusiveListNode*& next(IntrusiveListNode& node) { return node.m_next; }
    static IntrusiveListNode*& prev(IntrusiveListNode& node) { return node.m_prev; }
};

} // namespace ember::detail

using namespace ember;

namespace
{

struct Item
{
    s32 value = 0;
    IntrusiveListNode a_node;
    IntrusiveListNode b_node;
};

using ListA = IntrusiveList<Item, &Item::a_node>;
using ListB = IntrusiveList<Item, &Item::b_node>;

// The values in iteration order equal `expected`, and backwards through prev() as well.
template<typename List>
bool order_is(List& list, std::span<const s32> expected)
{
    if (list.size() != expected.size())
    {
        return false;
    }

    u32 index = 0;

    for (const Item& item : list)
    {
        if (item.value != expected[index++])
        {
            return false;
        }
    }

    if (list.empty())
    {
        return true;
    }

    index = static_cast<u32>(expected.size());

    for (Item* item = &list.back(); item != nullptr; item = list.prev(*item))
    {
        if (item->value != expected[--index])
        {
            return false;
        }
    }

    return index == 0 && list.validate();
}

} // namespace

EMBER_TEST(IntrusiveList, InsertAndRemove)
{
    Item items[6];

    for (s32 i = 0; i < 6; ++i)
    {
        items[i].value = i;
    }

    ListA list; // Declared after the items: destroyed (and unlinks) first.
    EMBER_CHECK(list.empty());
    EMBER_CHECK(list.validate());

    list.push_back(items[1]);
    list.push_back(items[2]);
    list.push_front(items[0]);
    list.insert_before(items[2], items[3]);
    list.insert_after(items[2], items[4]);
    const s32 inserted[] = { 0, 1, 3, 2, 4 };
    EMBER_CHECK(order_is(list, inserted));
    EMBER_CHECK_EQ(list.front().value, 0);
    EMBER_CHECK_EQ(list.back().value, 4);
    EMBER_CHECK(list.contains(items[3]));
    EMBER_CHECK(!list.contains(items[5]));

    list.remove(items[3]);
    EMBER_CHECK(!items[3].a_node.is_linked());
    const s32 removed[] = { 0, 1, 2, 4 };
    EMBER_CHECK(order_is(list, removed));

    EMBER_CHECK_EQ(list.pop_front().value, 0);
    EMBER_CHECK_EQ(list.pop_back().value, 4);
    const s32 popped[] = { 1, 2 };
    EMBER_CHECK(order_is(list, popped));

    EMBER_CHECK(list.next(items[2]) == nullptr);
    EMBER_CHECK(list.next(items[1]) == &items[2]);
    EMBER_CHECK(list.prev(items[1]) == nullptr);

    list.clear();
    EMBER_CHECK(list.empty());
    EMBER_CHECK(!items[1].a_node.is_linked());
    EMBER_CHECK(!items[2].a_node.is_linked());

    // Reusable after clear.
    list.push_back(items[5]);
    EMBER_CHECK_EQ(list.size(), 1u);
}

EMBER_TEST(IntrusiveList, OneObjectTwoLists)
{
    Item items[4];

    for (s32 i = 0; i < 4; ++i)
    {
        items[i].value = i;
    }

    ListA a;
    ListB b;

    for (Item& item : items)
    {
        a.push_back(item);
        b.push_front(item);
    }

    a.remove(items[1]);
    const s32 a_order[] = { 0, 2, 3 };
    const s32 b_order[] = { 3, 2, 1, 0 };
    EMBER_CHECK(order_is(a, a_order));
    EMBER_CHECK(order_is(b, b_order));
    EMBER_CHECK(items[1].b_node.is_linked());
}

EMBER_TEST(IntrusiveList, CopiedObjectStartsUnlinked)
{
    Item original;
    original.value = 7;
    ListA list;
    list.push_back(original);

    Item copy = original;
    EMBER_CHECK_EQ(copy.value, 7);
    EMBER_CHECK(!copy.a_node.is_linked());
    EMBER_CHECK(original.a_node.is_linked());

    copy = original; // Assignment keeps the copy's own (unlinked) state.
    EMBER_CHECK(!copy.a_node.is_linked());
    EMBER_CHECK_EQ(list.size(), 1u);
}

EMBER_TEST(IntrusiveList, ValidateCatchesCorruption)
{
    using detail::IntrusiveListTestAccess;

    Item extra; // Declared before the list, so it outlives it.
    Item items[3];
    ListA list;

    for (Item& item : items)
    {
        list.push_back(item);
    }

    EMBER_CHECK(list.validate());

    // A forward link that skips a node: its successor no longer points back.
    IntrusiveListNode* const saved = IntrusiveListTestAccess::next(items[0].a_node);
    IntrusiveListTestAccess::next(items[0].a_node) = &items[2].a_node;
    EMBER_CHECK(!list.validate());
    IntrusiveListTestAccess::next(items[0].a_node) = saved;
    EMBER_CHECK(list.validate());

    // A node spliced in behind the list's back, links symmetric: the count disagrees with size().
    IntrusiveListNode* const sentinel = IntrusiveListTestAccess::next(items[2].a_node);
    IntrusiveListTestAccess::next(items[2].a_node) = &extra.a_node;
    IntrusiveListTestAccess::prev(extra.a_node) = &items[2].a_node;
    IntrusiveListTestAccess::next(extra.a_node) = sentinel;
    IntrusiveListTestAccess::prev(*sentinel) = &extra.a_node;
    EMBER_CHECK(!list.validate());

    IntrusiveListTestAccess::next(items[2].a_node) = sentinel;
    IntrusiveListTestAccess::prev(*sentinel) = &items[2].a_node;
    IntrusiveListTestAccess::next(extra.a_node) = nullptr;
    IntrusiveListTestAccess::prev(extra.a_node) = nullptr;
    EMBER_CHECK(list.validate());
}
