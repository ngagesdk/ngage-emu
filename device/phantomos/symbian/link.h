/* PhantomLink (https://github.com/ngagesdk/PhantomLink) for games: games play over
 * Bluetooth by a library they bring along, GAMECOMMS.DLL. PhantomLink has one of its
 * own for each version of it. When they are on the card, a game gets that one, and the
 * game's own file stays as it is. For epoc.c, part of kernel.h's "kernel". */
#define LINK_FOLDER "/card/nglinux/link"

/* The first half of the MD5 sum of each version, see COMPATIBILITY.md there. v0 was in
 * no game. */
static const u32 link_versions[][2] = { /* v1 to v11 */
                                        { 0xdd5cc279, 0x87c27219 },
                                        { 0xeafd6388, 0x631c7f89 },
                                        { 0xc7c3fbf6, 0xcf0eae45 },
                                        { 0x0184f1c2, 0x5f63d02c },
                                        { 0x2017d3e8, 0x713d764a },
                                        { 0x7c3702bb, 0x7f596153 },
                                        { 0xee487ff0, 0x00a6cc44 },
                                        { 0xce0fc1d4, 0x8ddab6bf },
                                        { 0xa1b1c86a, 0x67b390e4 },
                                        { 0x47f57d82, 0x0d21bc17 },
                                        { 0x06635375, 0x92b148ef }
};

static void md5_block(u32 *sum, const u8 *p)
{
    /* floor(2^32 * abs(sin(i + 1))) */
    static const u32 add[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391
    };
    static const u8 turn[4][4] = { { 7, 12, 17, 22 }, { 5, 9, 14, 20 }, { 4, 11, 16, 23 }, { 6, 10, 15, 21 } };
    u32 a = sum[0], b = sum[1], c = sum[2], d = sum[3], w[16];
    int i;

    memcpy(w, p, 64);
    for (i = 0; i < 64; i++) {
        u32 f, t = turn[i / 16][i % 4];
        int g;
        switch (i / 16) {
        case 0:
            f = (b & c) | (~b & d);
            g = i;
            break;
        case 1:
            f = (d & b) | (~d & c);
            g = (5 * i + 1) % 16;
            break;
        case 2:
            f = b ^ c ^ d;
            g = (3 * i + 5) % 16;
            break;
        default:
            f = c ^ (b | ~d);
            g = 7 * i % 16;
            break;
        }
        f += a + add[i] + w[g];
        a = d;
        d = c;
        c = b;
        b += f << t | f >> (32 - t);
    }
    sum[0] += a;
    sum[1] += b;
    sum[2] += c;
    sum[3] += d;
}

static void md5(u32 *sum, const u8 *p, u32 length)
{
    u8 end[128] = { 0 };
    u32 left = length % 64, size = left < 56 ? 64 : 128, bits = length * 8, i;

    sum[0] = 0x67452301;
    sum[1] = 0xefcdab89;
    sum[2] = 0x98badcfe;
    sum[3] = 0x10325476;
    for (i = 0; i + 64 <= length; i += 64) {
        md5_block(sum, p + i);
    }
    memcpy(end, p + i, left);
    end[left] = 0x80;
    memcpy(end + size - 8, &bits, 4);
    for (i = 0; i < size; i += 64) {
        md5_block(sum, end + i);
    }
}

/* Its address, lowest byte first, and channel. 0: none was chosen */
static int link_bridge(u8 *address, u8 *channel)
{
    char chosen[16];
    int fd = open(LINK_FOLDER "/bridge.txt", O_RDONLY), n = fd < 0 ? 0 : (int)read(fd, chosen, 15), i;

    if (fd >= 0) {
        close(fd);
    }
    if (n < 15) { /* address, blank, channel in two digits */
        return 0;
    }
    memset(address, 0, 6);
    for (i = 0; i < 12; i++) {
        int c = chosen[i] >= 'a' ? chosen[i] - 32 : chosen[i], v = c >= 'A' ? c - 'A' + 10 : c - '0';
        if (v < 0 || v > 15) {
            return 0;
        }
        address[5 - i / 2] = (u8)(address[5 - i / 2] << 4 | v);
    }
    *channel = (u8)((chosen[13] - '0') * 10 + chosen[14] - '0');
    return 1;
}

/* The bridge that was chosen in Linux ("Link", see ui/bridge.h), for the library: it reads
 * it from its settings on C:, which each game has for itself. 0 if there is none. */
static int link_settings(void)
{
    char fresh[PATH_SIZE + 4];
    static const char *const folders[] = { "nglinux", "nglinux/c", "nglinux/c/system", "nglinux/c/system/data" };
    char chosen[80], text[80], old[2048], path[PATH_SIZE];
    int fd = open(LINK_FOLDER "/bridge.txt", O_RDONLY), n = fd < 0 ? 0 : (int)read(fd, chosen, sizeof chosen - 1), i;

    if (fd >= 0) {
        close(fd);
    }
    if (n < 15) { /* address, blank, channel in two digits */
        return 0;
    }
    chosen[12] = 0;
    snprintf(text, sizeof text, "[Bridge]\r\nAddress=%s\r\nChannel=%d\r\n", chosen, (chosen[13] - '0') * 10 + chosen[14] - '0');
    snprintf(path, sizeof path, "%s/system/data/gamecomms.ini", c_folder);
    fd = open(path, O_RDONLY);
    n = fd < 0 ? 0 : (int)read(fd, old, sizeof old - 1);
    if (fd >= 0) {
        close(fd);
    }
    old[n > 0 ? n : 0] = 0;
    if (strstr(old, text)) { /* with what the user may have added */
        return 1;
    }
    if (writable(path)) {
        return 0;
    }
    for (i = 0; i < 4; i++) {
        char folder[PATH_SIZE];
        snprintf(folder, sizeof folder, "%s/%s", card_folder, folders[i]);
        mkdir(folder, 0755);
    }
    snprintf(fresh, sizeof fresh, "%s.new", path);
    fd = open(fresh, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return 0;
    }
    n = write(fd, text, strlen(text)) == (ssize_t)strlen(text);
    close(fd);
    if (!n || my_syscall2(__NR_rename, fresh, path)) {
        unlink(fresh);
        return 0;
    }
    return 1;
}

/* fd is a game's GAMECOMMS.DLL. If PhantomLink has one for it, path becomes that one's. */
static void link_replace(int fd, char *path, u32 size)
{
    char other[64];
    u32 sum[4], i;
    int length = (int)lseek(fd, 0, SEEK_END), own;
    const u8 *file;

    if (length <= 0 || access(LINK_FOLDER, F_OK)) {
        return;
    }
    file = mmap(0, (u32)length, PROT_READ, MAP_PRIVATE, fd, 0);
    if (!file || file == MAP_FAILED) {
        return;
    }
    md5(sum, file, (u32)length);
    munmap((void *)file, (u32)length);
    for (i = 0; i < sizeof link_versions / sizeof link_versions[0]; i++) {
        if (link_versions[i][0] == sum[0] && link_versions[i][1] == sum[1]) {
            snprintf(other, sizeof other, LINK_FOLDER "/gamecomms_v%d.dll", (int)i + 1);
            own = link_settings() ? open(other, O_RDONLY) : -1;
            if (own >= 0) {
                close(own);
                strlcpy(path, other, size);
                say("PhantomLink's GameComms, v%d\n", (int)i + 1);
            }
            return;
        }
    }
    say("GameComms of a version that PhantomLink does not know\n");
}
