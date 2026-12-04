// The intrusive list (lib/list.h): order kept, nodes taken from anywhere, the container found from its node.
#include "lib/list.h"
#include "test.h"

struct Item {
    int value;
    struct ListNode node;
};

TEST(aNewListIsEmpty) {
    struct ListNode list;
    listInit(&list);
    CHECK(listEmpty(&list));
    CHECK_EQUAL(listFirst(&list), nullptr);
}

TEST(itemsComeOutInTheOrderAddedAtTheTail) {
    struct ListNode list;
    listInit(&list);
    struct Item items[3] = {{.value = 1}, {.value = 2}, {.value = 3}};
    for (int index = 0; index < 3; index++) {
        listAddTail(&list, &items[index].node);
    }
    CHECK(!listEmpty(&list));
    int expected = 1;
    for (struct ListNode *node = list.next; node != &list; node = node->next) {
        CHECK_EQUAL(LIST_ENTRY(node, struct Item, node)->value, expected);
        expected++;
    }
    CHECK_EQUAL(expected, 4);
}

TEST(firstIsTheOldestItem) {
    struct ListNode list;
    listInit(&list);
    struct Item first = {.value = 1};
    struct Item second = {.value = 2};
    listAddTail(&list, &first.node);
    listAddTail(&list, &second.node);
    CHECK_EQUAL(listFirst(&list), &first.node);
}

TEST(removingFromTheMiddleKeepsTheRestLinked) {
    struct ListNode list;
    listInit(&list);
    struct Item items[3] = {{.value = 1}, {.value = 2}, {.value = 3}};
    for (int index = 0; index < 3; index++) {
        listAddTail(&list, &items[index].node);
    }
    listRemove(&items[1].node);
    CHECK_EQUAL(list.next, &items[0].node);
    CHECK_EQUAL(items[0].node.next, &items[2].node);
    CHECK_EQUAL(items[2].node.prev, &items[0].node);
    CHECK_EQUAL(list.prev, &items[2].node);
}

TEST(aRemovedNodeIsUnlinked) {
    struct ListNode list;
    listInit(&list);
    struct Item item = {.value = 1};
    listAddTail(&list, &item.node);
    CHECK(listLinked(&item.node));
    listRemove(&item.node);
    CHECK(!listLinked(&item.node));
    CHECK(listEmpty(&list));
}
