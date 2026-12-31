/* Notes and lists in the Linux user interface (device/phantomos/ui/notes.h) */
#include "test.h"

#include "../device/phantomos/ui/notes.h"

#include <string.h>

#define CHECK(x) CHECK_EQ(#x, !(x), 0)

void test_notes(void)
{
    static char s[NOTE_MAX + 1];
    char line[16];
    int done, i;

    strcpy(s, "Shopping");
    CHECK(note_count(s, &done) == 0 && !note_item(s, 0));
    CHECK(note_add(s, "milk") && note_add(s, "bread") && note_add(s, "tea"));
    CHECK(!strcmp(s, "Shopping\n[ ] milk\n[ ] bread\n[ ] tea\n"));
    note_toggle(note_item(s, 1));
    CHECK(note_count(s, &done) == 3 && done == 1);
    note_line(line, sizeof line, note_item(s, 1));
    CHECK(!strcmp(line, "bread"));
    note_line(line, 4, s);
    CHECK(!strcmp(line, "Sho"));
    CHECK(note_move(s, 1, -1) == 0 && !strcmp(s, "Shopping\n[x] bread\n[ ] milk\n[ ] tea\n"));
    CHECK(note_move(s, 0, -1) == 0 && note_move(s, 2, 1) == 2);
    CHECK(note_move(s, 1, 1) == 2 && !strcmp(s, "Shopping\n[x] bread\n[ ] tea\n[ ] milk\n"));
    CHECK(note_change(s, note_item(s, 1), "green tea") && note_change(s, s, "Buy"));
    CHECK(!strcmp(s, "Buy\n[x] bread\n[ ] green tea\n[ ] milk\n"));
    note_remove_done(s);
    CHECK(!strcmp(s, "Buy\n[ ] green tea\n[ ] milk\n"));
    note_remove(note_item(s, 1));
    CHECK(!strcmp(s, "Buy\n[ ] green tea\n"));

    strcpy(s, "[ ] a\n[X] b"); /* as a PC may leave it: without a last end of line */
    CHECK(note_move(s, 1, -1) == 0 && !strcmp(s, "[X] b\n[ ] a"));
    CHECK(note_add(s, "c") && !strcmp(s, "[X] b\n[ ] a\n[ ] c\n"));
    CHECK(!note_box("[") && !note_box("[ ") && !note_box("[ ]") && !note_box("[y] a") && !note_box(""));

    strcpy(s, "Buy\nmilk\n\n[x] tea\nbread");
    CHECK(note_to_list(s) && !strcmp(s, "Buy\n[ ] milk\n\n[x] tea\n[ ] bread") && !note_to_list(s));
    strcpy(s, "milk");
    CHECK(note_to_list(s) && !strcmp(s, "[ ] milk"));
    memset(s, 'a', NOTE_ITEM + 1);
    s[NOTE_ITEM + 1] = 0;
    CHECK(!note_to_list(s) && s[0] == 'a');
    for (i = 0, s[0] = 0; note_add(s, "0123456789"); i++) {
        CHECK(strlen(s) <= NOTE_MAX);
    }
    CHECK(i == NOTE_MAX / 15 && !note_change(s, s, "a text that is much longer than the one there was before, to have no room"));
}
