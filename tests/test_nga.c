/* Apps with their source code inside (device/phantomos/ui/nga.h). */
#include "../device/phantomos/ui/nga.h"
#include "test.h"

static int count(const char *s) { return nga_count(s, (int)strlen(s)); }

static void put4(unsigned char *b, unsigned int v)
{
    b[0] = (unsigned char)v;
    b[1] = (unsigned char)(v >> 8);
    b[2] = (unsigned char)(v >> 16);
    b[3] = (unsigned char)(v >> 24);
}

void test_nga(void)
{
    unsigned char b[NGA_END] = NGA_MARK;
    const unsigned int size = 1000 + 300 + NGA_END + NGA_LABEL;
    static const unsigned char packed[] = "\001\040\000\337\377" /* one block as it is, 32 bytes */
                                          "a.c\n25\nint main(void){return 1;}";
    unsigned char out[32];
    NgaEnd e;

    put4(b + 8, 1000);
    put4(b + 12, 300);
    put4(b + 16, 900);
    put4(b + 20, 0x12345678);
    CHECK_EQ("nga end", nga_end(&e, b, size), 1);
    CHECK_EQ("nga program", e.program, 1000);
    CHECK_EQ("nga packed", e.packed, 300);
    CHECK_EQ("nga whole", e.whole, 900);
    CHECK_EQ("nga crc", e.crc, 0x12345678u);
    CHECK_EQ("nga end", nga_end(&e, b, size + 1), 0);
    put4(b + 16, NGA_MOST + 1);
    CHECK_EQ("nga end", nga_end(&e, b, size), 0);
    put4(b + 16, 0); /* no source */
    CHECK_EQ("nga end", nga_end(&e, b, size), 0);
    put4(b + 16, 900);
    put4(b + 8, 0xFFFFFFFFu); /* sums that go round */
    put4(b + 12, 1301);
    CHECK_EQ("nga end", nga_end(&e, b, size), 0);
    b[0] = 'X';
    CHECK_EQ("nga end", nga_end(&e, b, size), 0);

    CHECK_EQ("nga unpacks", pk_inflate(packed, sizeof packed - 1, out, 32), 1);
    CHECK_EQ("nga unpacked", nga_count((const char *)out, 32), 1);
    CHECK_EQ("nga cut", pk_inflate(packed, sizeof packed - 2, out, 32), 0);

    CHECK_EQ("nga files", count("a.c\n25\nint main(void){return 0;}\n"), 0); /* one is left over */
    CHECK_EQ("nga files", count("a.c\n26\nint main(void){return 0;}\n"), 1);
    CHECK_EQ("nga files", count("a.c\n26\nint main(void){return 0;}\nsub/b.h\n2\n//"), 2);
    CHECK_EQ("nga files", count("a.txt\n26\nint main(void){return 0;}\n"), 0); /* no code */
    CHECK_EQ("nga files", count("a.c\n27\n                          \n"), 0);
    CHECK_EQ("nga files", count("a.c\n0\n"), 0);
    CHECK_EQ("nga files", count(""), 0);
    CHECK_EQ("nga files", count("a.c\n99999999\nint main(void){return 0;}\n"), 0);
    CHECK_EQ("nga files", count("a.c\n-5\nint main(void){return 0;}\n"), 0);
    CHECK_EQ("nga files", count("../a.c\n26\nint main(void){return 0;}\n"), 0);
    CHECK_EQ("nga files", count("/a.c\n26\nint main(void){return 0;}\n"), 0);
    CHECK_EQ("nga files", count("x/../a.c\n26\nint main(void){return 0;}\n"), 0);
    CHECK_EQ("nga files", count("c:a.c\n26\nint main(void){return 0;}\n"), 0);
}
