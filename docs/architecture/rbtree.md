# The red-black tree

Covers: `src/lib/rbtree.c`, `src/lib/rbtree.h`

A balanced search tree for the kernel: the vmalloc area's free and busy ranges first (`ROADMAP.md`), later the scheduler and a process's memory map. Shaped as Linux's: intrusive, and augmented by a callback. Why this tree and not vmem's lists: `docs/research/VMALLOC.md`. Tests: `tests/rbtree_test.c`.

## The shape

- **Intrusive:** a `struct RbNode` (24 bytes) lives inside the caller's struct, found back with `RB_ENTRY`, Linux's `container_of`; the tree allocates nothing, so it can sit under the allocators themselves.
- **The colour** is the lowest bit of the parent's address (`parentAndColour`), as Linux's: nodes are aligned to 8, so the bit is free and the node one word smaller.
- **Keys are the caller's:** it walks down by its own key and hands `rbInsert` the parent and the link it stopped at (`&parent->left`, `&parent->right`, or `&tree->root`), as Linux's `rb_link_node`; equal keys go where the caller puts them. The tree then recolours and rotates.
- **In order:** `rbFirst`, `rbLast`, `rbNext`, `rbPrevious`; `rbParent` for a walk up.

## The rules

Every node red or black, the root black, no red node under a red one, and every path from a node down to a missing child through the same number of black nodes. The shortest possible path is all black and the longest alternates, so no path is more than twice another and the depth stays at most 2 log2(n + 1).

- **Insert:** the new node goes in red. Under a red parent with a red uncle, both turn black and the grandparent red, moving the problem two levels up; with a black uncle, at most two rotations end it.
- **Erase:** a node with two children swaps places with the next node in order, which has at most one. Taking out a black node leaves one path a black short: a red sibling is turned black by a rotation first; a black sibling with black children turns red and the shortage moves up; one with a red child ends it in at most two rotations.
- These are the textbook's (Cormen et al., chapter 13), with `nullptr` for a missing child instead of a shared sentinel.

## Augmented

A tree can keep a value in each node computed from its children's: the largest free range below, for the vmalloc area; the largest gap between regions, for an address space's search. The caller's `RbUpdate` recomputes one node; the tree calls it on every node from a change up to the root, and on the two nodes of each rotation, lower first, since a rotation keeps the pair's subtree the same nodes. `nullptr` for a tree with no value. `rbPropagate` runs the same walk up for a node whose own value changed in place (a range grown or shrunk).

- **No early stop** yet: the walk up goes to the root even where a value came out unchanged; O(log n) either way, and stopping early waits for a measurement saying the walk matters.

## Cost

An insert or erase: a walk of the depth, at most 2 log2(n + 1), and at most 3 rotations; the update callback on at most about 3 × the depth nodes (an insert into 1023 updates at most 60, tested). No memory beyond the caller's nodes.

## Tests

Every rule checked after every change: key order both ways, parent links, no red under red, equal black heights, the depth bound, and two augmented values (the subtree's size and its largest key) against a recount. Keys in order (a plain search tree's worst case), the root erased 255 times, equal keys, and 20000 random inserts and erases over 500 items against a sorted array.
