// Chapter 2: when it crashes (run -g crash.c to see variables too)
#include <stdio.h>
#include <string.h>

struct item {
    char name[16];
    int price;
};

static int total_price(struct item *items, int n)
{
    int sum = 0;
    for (int i = 0; i < n; i++)
        sum += items[i].price;
    return sum;
}

int main(void)
{
    struct item shop[3] = {{"apple", 120}, {"bread", 250}, {"milk", 180}};
    printf("total = %d\n", total_price(shop, 3));

    struct item *found = NULL;
    for (int i = 0; i < 3; i++)
        if (strcmp(shop[i].name, "cheese") == 0)
            found = &shop[i];
    printf("cheese costs %d\n", found->price);   // found is NULL if not found
    return 0;
}
