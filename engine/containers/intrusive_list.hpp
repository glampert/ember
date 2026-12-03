// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: intrusive_list.hpp
// Brief: IntrusiveList<T, &T::node>: a doubly linked list through nodes embedded in the objects.
//        It allocates nothing and never owns its objects.
//
//   struct Voice { IntrusiveListNode active_node; IntrusiveListNode free_node; ... };
//   IntrusiveList<Voice, &Voice::active_node> active;    // one object, several lists
//   active.push_back(voice);
//   for (Voice& v : active) { ... }
//   active.remove(voice);
//
// A node is unlinked when its object is destroyed (asserted). Copying an object does not copy its
// list membership: the copy's node starts unlinked. The list is circular through a sentinel node.
//
// Every operation checks the invariants it relies on in assert builds: an inserted node is not in a
// list, a removed node or position belongs to this list, its neighbours point back at it, and the
// sentinel's links are consistent. Tracking builds (EMBER_ENABLE_MEM_TRACKING) also walk the whole
// list with validate() after every change.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/types.hpp"

#include <type_traits>

namespace ember
{
namespace detail
{
struct IntrusiveListTestAccess; // Tests corrupt links on purpose to check validate().
} // namespace detail

class IntrusiveListNode final
{
public:
    constexpr IntrusiveListNode() = default;

    // A copy starts unlinked; assignment leaves this node's own links alone.
    constexpr IntrusiveListNode(const IntrusiveListNode&) {}
    IntrusiveListNode& operator=(const IntrusiveListNode&) { return *this; }

#if EMBER_ENABLE_ASSERTS
    ~IntrusiveListNode() { EMBER_ASSERT_MSG(!is_linked(), "IntrusiveListNode destroyed while in a list"); }
#endif // EMBER_ENABLE_ASSERTS

    bool is_linked() const { return m_next != nullptr; }

private:
    template<typename T, IntrusiveListNode T::* Member>
    friend class IntrusiveList;
    friend struct detail::IntrusiveListTestAccess;

    IntrusiveListNode* m_prev = nullptr;
    IntrusiveListNode* m_next = nullptr;

#if EMBER_ENABLE_ASSERTS
    const void* m_owner = nullptr; // The list this node is in.
#endif                             // EMBER_ENABLE_ASSERTS
};

template<typename T, IntrusiveListNode T::* Member>
class IntrusiveList final
{
    using Node = IntrusiveListNode;

    template<bool Const>
    class Iterator final
    {
    public:
        using NodePointer = std::conditional_t<Const, const Node*, Node*>;
        using Reference = std::conditional_t<Const, const T&, T&>;

        explicit Iterator(NodePointer node)
            : m_node{ node }
        {
        }

        Reference operator*() const { return *object_of(const_cast<Node*>(m_node)); }

        Iterator& operator++()
        {
            m_node = m_node->m_next;
            return *this;
        }

        bool operator==(const Iterator& other) const { return m_node == other.m_node; }

    private:
        NodePointer m_node;
    };

public:
    constexpr IntrusiveList()
    {
        m_head.m_prev = &m_head;
        m_head.m_next = &m_head;

#if EMBER_ENABLE_ASSERTS
        m_head.m_owner = this;
#endif // EMBER_ENABLE_ASSERTS
    }

    // Unlinks whatever is still in the list; the objects are not touched otherwise.
    ~IntrusiveList()
    {
        clear();
        m_head.m_prev = nullptr; // The sentinel is not "linked" any more.
        m_head.m_next = nullptr;
    }

    IntrusiveList(const IntrusiveList&) = delete;
    IntrusiveList& operator=(const IntrusiveList&) = delete;

    bool empty() const { return m_head.m_next == &m_head; }
    u32 size() const { return m_size; }

    T& front()
    {
        EMBER_ASSERT_MSG(!empty(), "front() of an empty IntrusiveList");
        return *object_of(m_head.m_next);
    }

    T& back()
    {
        EMBER_ASSERT_MSG(!empty(), "back() of an empty IntrusiveList");
        return *object_of(m_head.m_prev);
    }

    void push_front(T& item) { link_before(m_head.m_next, node_of(item)); }
    void push_back(T& item) { link_before(&m_head, node_of(item)); }

    // `position` must be in this list.
    void insert_before(T& position, T& item)
    {
        check_member(node_of(position));
        link_before(node_of(position), node_of(item));
    }

    void insert_after(T& position, T& item)
    {
        check_member(node_of(position));
        link_before(node_of(position)->m_next, node_of(item));
    }

    // `item` must be in this list.
    void remove(T& item) { unlink(node_of(item)); }

    T& pop_front()
    {
        T& item = front();
        remove(item);
        return item;
    }

    T& pop_back()
    {
        T& item = back();
        remove(item);
        return item;
    }

    // The neighbours of an item in this list; nullptr at either end.
    T* next(T& item)
    {
        check_member(node_of(item));
        Node* const node = node_of(item)->m_next;
        return node == &m_head ? nullptr : object_of(node);
    }

    T* prev(T& item)
    {
        check_member(node_of(item));
        Node* const node = node_of(item)->m_prev;
        return node == &m_head ? nullptr : object_of(node);
    }

    // Walks the list.
    bool contains(const T& item) const
    {
        const Node* const target = &(item.*Member);

        for (const Node* node = m_head.m_next; node != &m_head; node = node->m_next)
        {
            if (node == target)
            {
                return true;
            }
        }

        return false;
    }

    // Unlinks every item.
    void clear()
    {
        Node* node = m_head.m_next;

        while (node != &m_head)
        {
            Node* const next = node->m_next;
            reset_links(node);
            node = next;
        }

        m_head.m_prev = &m_head;
        m_head.m_next = &m_head;
        m_size = 0;
    }

    // Walks the whole list: every link symmetric, every node owned by this list (assert builds),
    // and the count matches size(). Tracking builds assert it after every change.
    bool validate() const
    {
        u32 count = 0;
        const Node* node = &m_head;

        do
        {
            const Node* const next = node->m_next;

            if (next == nullptr || next->m_prev != node)
            {
                return false;
            }

#if EMBER_ENABLE_ASSERTS
            if (next->m_owner != this)
            {
                return false;
            }
#endif // EMBER_ENABLE_ASSERTS

            node = next;

            // Also stops a cycle that never comes back to the sentinel.
            if (node != &m_head && ++count > m_size)
            {
                return false;
            }
        } while (node != &m_head);

        return count == m_size;
    }

    Iterator<false> begin() { return Iterator<false>{ m_head.m_next }; }
    Iterator<false> end() { return Iterator<false>{ &m_head }; }
    Iterator<true> begin() const { return Iterator<true>{ m_head.m_next }; }
    Iterator<true> end() const { return Iterator<true>{ &m_head }; }

private:
    static Node* node_of(T& item) { return &(item.*Member); }

    static T* object_of(Node* node)
    {
        u8* const bytes = reinterpret_cast<u8*>(node) - node_offset();
        return static_cast<T*>(static_cast<void*>(bytes));
    }

    // The node member's offset in T (offsetof cannot take a member pointer). It is measured on
    // suitably aligned storage that never holds a T: forming a member's address reads nothing,
    // and the optimizer folds the result to a constant.
    static usize node_offset()
    {
        alignas(T) static u8 s_probe[sizeof(T)];
        const T* const probe = static_cast<const T*>(static_cast<const void*>(s_probe));
        return static_cast<usize>(reinterpret_cast<const u8*>(&(probe->*Member)) - s_probe);
    }

    static void reset_links(Node* node)
    {
        node->m_prev = nullptr;
        node->m_next = nullptr;

#if EMBER_ENABLE_ASSERTS
        node->m_owner = nullptr;
#endif // EMBER_ENABLE_ASSERTS
    }

    // `node` (or the sentinel) is linked into this list and its neighbours point back at it.
    void check_member([[maybe_unused]] const Node* node) const
    {
        EMBER_ASSERT_MSG(node->m_next != nullptr && node->m_prev != nullptr, "IntrusiveList: the node is not linked");

#if EMBER_ENABLE_ASSERTS
        EMBER_ASSERT_MSG(node->m_owner == this, "IntrusiveList: the node belongs to another list");
#endif // EMBER_ENABLE_ASSERTS

        EMBER_ASSERT_MSG(node->m_prev->m_next == node && node->m_next->m_prev == node,
                         "IntrusiveList: the node's neighbours do not point back at it");
    }

    // The sentinel's links and the count agree; tracking builds walk everything.
    void check_list() const
    {
        EMBER_ASSERT_MSG(m_head.m_next->m_prev == &m_head && m_head.m_prev->m_next == &m_head,
                         "IntrusiveList: the sentinel's links are inconsistent");
        EMBER_ASSERT_MSG((m_size == 0) == empty(), "IntrusiveList: size %u disagrees with the links", m_size);

#if EMBER_ENABLE_MEM_TRACKING
        EMBER_ASSERT_MSG(validate(), "IntrusiveList: validate() failed (size %u)", m_size);
#endif // EMBER_ENABLE_MEM_TRACKING
    }

    void link_before(Node* position, Node* node)
    {
        EMBER_ASSERT_MSG(!node->is_linked(), "IntrusiveList: the node is already in a list");
        check_member(position);

        node->m_prev = position->m_prev;
        node->m_next = position;
        position->m_prev->m_next = node;
        position->m_prev = node;

#if EMBER_ENABLE_ASSERTS
        node->m_owner = this;
#endif // EMBER_ENABLE_ASSERTS

        ++m_size;
        check_list();
    }

    void unlink(Node* node)
    {
        EMBER_ASSERT_MSG(node != &m_head, "IntrusiveList: unlinking the sentinel");
        check_member(node);

        node->m_prev->m_next = node->m_next;
        node->m_next->m_prev = node->m_prev;
        reset_links(node);

        --m_size;
        check_list();
    }

    Node m_head;
    u32 m_size = 0;
};

} // namespace ember
