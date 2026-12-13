/*
 * huff.c — Lossless Huffman File Compressor & Decompressor in Pure C (Zero Dependencies)
 *
 * File format (.huff):
 *   [4 bytes]  Magic bytes: "HUFF"
 *   [8 bytes]  Original uncompressed file size (uint64_t, little-endian)
 *   [2 bytes]  Number of unique byte symbols (uint16_t: 0..256)
 *   [N * 9B]   Frequency table: for each unique symbol -> (1B symbol + 8B uint64_t freq)
 *   [payload]  Huffman-encoded bitstream packed MSB-first into bytes
 *
 * Compile: gcc -O2 -Wall -Wextra huff.c -o huff
 * Usage:
 *   ./huff -c input.txt output.huff   (compress)
 *   ./huff -d output.huff restored.txt (decompress)
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- 1. Binary Tree Node ---------- */
typedef struct Node {
    uint8_t      symbol;   /* Valid byte value (0..255) for leaf nodes */
    uint64_t     freq;     /* How many times this byte (or subtree) appears */
    struct Node *left;     /* Bit '0' branch (NULL for leaves) */
    struct Node *right;    /* Bit '1' branch (NULL for leaves) */
} Node;

static Node *new_node(uint8_t sym, uint64_t freq, Node *left, Node *right) {
    Node *n = (Node *)malloc(sizeof(Node));
    if (!n) { fprintf(stderr, "Out of memory\n"); exit(1); }
    n->symbol = sym;
    n->freq   = freq;
    n->left   = left;
    n->right  = right;
    return n;
}

static void free_tree(Node *n) {
    if (!n) return;
    free_tree(n->left);
    free_tree(n->right);
    free(n);
}

/* ---------- 2. Min-Heap Priority Queue (max 256 leaves) ---------- */
typedef struct {
    Node *data[512];
    int   size;
} MinHeap;

static void heap_swap(Node **a, Node **b) {
    Node *tmp = *a; *a = *b; *b = tmp;
}

static void heap_push(MinHeap *h, Node *n) {
    int i = h->size++;
    h->data[i] = n;
    while (i > 0) {
        int parent = (i - 1) / 2;
        if (h->data[parent]->freq <= h->data[i]->freq) break;
        heap_swap(&h->data[parent], &h->data[i]);
        i = parent;
    }
}

static Node *heap_pop(MinHeap *h) {
    Node *top = h->data[0];
    h->data[0] = h->data[--h->size];
    int i = 0;
    while (1) {
        int left = 2 * i + 1, right = 2 * i + 2, smallest = i;
        if (left  < h->size && h->data[left]->freq  < h->data[smallest]->freq) smallest = left;
        if (right < h->size && h->data[right]->freq < h->data[smallest]->freq) smallest = right;
        if (smallest == i) break;
        heap_swap(&h->data[i], &h->data[smallest]);
        i = smallest;
    }
    return top;
}

/* ---------- 3. Build Huffman Tree From 256-Byte Frequency Table ---------- */
static Node *build_tree(const uint64_t freq[256]) {
    MinHeap h = { .size = 0 };
    for (int s = 0; s < 256; s++) {
        if (freq[s] > 0) heap_push(&h, new_node((uint8_t)s, freq[s], NULL, NULL));
    }
    if (h.size == 0) return NULL;
    /* Edge case: file has only 1 unique byte (e.g. "aaaaaa") -> wrap in parent so code has >= 1 bit */
    if (h.size == 1) {
        Node *only = heap_pop(&h);
        return new_node(0, only->freq, only, NULL);
    }
    while (h.size > 1) {
        Node *a = heap_pop(&h); /* smallest frequency -> left ('0') */
        Node *b = heap_pop(&h); /* 2nd smallest       -> right ('1') */
        heap_push(&h, new_node(0, a->freq + b->freq, a, b));
    }
    return heap_pop(&h);
}

/* ---------- 4. Walk Tree to Build Bit-Code Lookup Table ---------- */
typedef struct {
    uint64_t bits; /* Up to 64-bit code packed LSB-aligned */
    uint8_t  len;  /* Number of valid bits (1..64) */
} Code;

static void build_codes(const Node *n, uint64_t bits, uint8_t depth, Code table[256]) {
    if (!n) return;
    if (!n->left && !n->right) {
        table[n->symbol].bits = bits;
        table[n->symbol].len  = depth;
        return;
    }
    build_codes(n->left,  (bits << 1) | 0ULL, depth + 1, table);
    build_codes(n->right, (bits << 1) | 1ULL, depth + 1, table);
}

/* ---------- 5. Bit-Level Writer & Reader (Pack Individual Bits Into Bytes) ---------- */
typedef struct {
    FILE    *fp;
    uint8_t  buf;   /* Current byte being assembled (8 bits) */
    int      count; /* How many bits are currently inside buf (0..7) */
} BitWriter;

static void bw_write_bit(BitWriter *bw, int bit) {
    bw->buf = (uint8_t)((bw->buf << 1) | (bit & 1));
    bw->count++;
    if (bw->count == 8) {
        fputc(bw->buf, bw->fp);
        bw->buf = 0;
        bw->count = 0;
    }
}

static void bw_write_code(BitWriter *bw, Code c) {
    for (int i = c.len - 1; i >= 0; i--) {
        bw_write_bit(bw, (int)((c.bits >> i) & 1ULL));
    }
}

static void bw_flush(BitWriter *bw) {
    if (bw->count > 0) {
        bw->buf <<= (8 - bw->count); /* Pad final partial byte with trailing 0 bits */
        fputc(bw->buf, bw->fp);
        bw->buf = 0;
        bw->count = 0;
    }
}

typedef struct {
    FILE    *fp;
    uint8_t  buf;
    int      bits_left;
} BitReader;

static int br_read_bit(BitReader *br) {
    if (br->bits_left == 0) {
        int ch = fgetc(br->fp);
        if (ch == EOF) return -1;
        br->buf = (uint8_t)ch;
        br->bits_left = 8;
    }
    br->bits_left--;
    return (br->buf >> br->bits_left) & 1;
}

/* ---------- 6. Little-Endian Header Helpers ---------- */
static void write_u16(FILE *fp, uint16_t v) {
    uint8_t b[2] = { (uint8_t)(v & 0xFF), (uint8_t)(v >> 8) };
    fwrite(b, 1, 2, fp);
}
static void write_u64(FILE *fp, uint64_t v) {
    uint8_t b[8];
    for (int i = 0; i < 8; i++) b[i] = (uint8_t)((v >> (8 * i)) & 0xFF);
    fwrite(b, 1, 8, fp);
}
static uint16_t read_u16(FILE *fp) {
    uint8_t b[2] = {0};
    if (fread(b, 1, 2, fp) != 2) { fprintf(stderr, "Truncated header\n"); exit(1); }
    return (uint16_t)(b[0] | ((uint16_t)b[1] << 8));
}
static uint64_t read_u64(FILE *fp) {
    uint8_t b[8] = {0};
    if (fread(b, 1, 8, fp) != 8) { fprintf(stderr, "Truncated header\n"); exit(1); }
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= ((uint64_t)b[i] << (8 * i));
    return v;
}

/* ---------- 7. Compress & Decompress ---------- */
static int compress_file(const char *in_path, const char *out_path) {
    FILE *fin = fopen(in_path, "rb");
    if (!fin) { perror(in_path); return 1; }

    uint64_t freq[256] = {0};
    uint64_t orig_size = 0;
    int ch;
    while ((ch = fgetc(fin)) != EOF) {
        freq[(uint8_t)ch]++;
        orig_size++;
    }

    uint16_t unique = 0;
    for (int s = 0; s < 256; s++) if (freq[s] > 0) unique++;

    FILE *fout = fopen(out_path, "wb");
    if (!fout) { perror(out_path); fclose(fin); return 1; }

    /* Write header: magic + original byte count + symbol frequency table */
    fwrite("HUFF", 1, 4, fout);
    write_u64(fout, orig_size);
    write_u16(fout, unique);
    for (int s = 0; s < 256; s++) {
        if (freq[s] > 0) {
            fputc(s, fout);
            write_u64(fout, freq[s]);
        }
    }

    if (orig_size > 0) {
        Node *root = build_tree(freq);
        Code table[256] = {{0}};
        build_codes(root, 0, 0, table);

        rewind(fin);
        BitWriter bw = { .fp = fout, .buf = 0, .count = 0 };
        while ((ch = fgetc(fin)) != EOF) {
            bw_write_code(&bw, table[(uint8_t)ch]);
        }
        bw_flush(&bw);
        free_tree(root);
    }

    long comp_size = ftell(fout);
    fclose(fin);
    fclose(fout);

    double saved = orig_size ? 100.0 * (1.0 - (double)comp_size / (double)orig_size) : 0.0;
    printf("Compressed %llu bytes -> %ld bytes (%.1f%% smaller, %u unique bytes)\n",
           (unsigned long long)orig_size, comp_size, saved, unique);
    return 0;
}

static int decompress_file(const char *in_path, const char *out_path) {
    FILE *fin = fopen(in_path, "rb");
    if (!fin) { perror(in_path); return 1; }

    char magic[4] = {0};
    if (fread(magic, 1, 4, fin) != 4 || memcmp(magic, "HUFF", 4) != 0) {
        fprintf(stderr, "Invalid .huff file (bad magic header)\n");
        fclose(fin);
        return 1;
    }

    uint64_t orig_size = read_u64(fin);
    uint16_t unique    = read_u16(fin);
    if (unique > 256) { fprintf(stderr, "Corrupt header\n"); fclose(fin); return 1; }

    uint64_t freq[256] = {0};
    for (uint16_t i = 0; i < unique; i++) {
        int sym = fgetc(fin);
        if (sym == EOF) { fprintf(stderr, "Truncated table\n"); fclose(fin); return 1; }
        freq[(uint8_t)sym] = read_u64(fin);
    }

    FILE *fout = fopen(out_path, "wb");
    if (!fout) { perror(out_path); fclose(fin); return 1; }

    if (orig_size > 0) {
        Node *root = build_tree(freq);
        BitReader br = { .fp = fin, .buf = 0, .bits_left = 0 };
        /* Stop at exact orig_size bytes so trailing padding bits in the final byte are ignored */
        for (uint64_t written = 0; written < orig_size; written++) {
            const Node *cur = root;
            while (cur->left || cur->right) {
                int bit = br_read_bit(&br);
                if (bit < 0) { fprintf(stderr, "Unexpected EOF in bitstream\n"); free_tree(root); fclose(fin); fclose(fout); return 1; }
                cur = (bit == 0) ? cur->left : cur->right;
            }
            fputc(cur->symbol, fout);
        }
        free_tree(root);
    }

    fclose(fin);
    fclose(fout);
    printf("Decompressed %llu bytes cleanly -> %s\n", (unsigned long long)orig_size, out_path);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 4) {
        fprintf(stderr, "Usage:\n  %s -c <input> <output.huff>\n  %s -d <input.huff> <restored>\n", argv[0], argv[0]);
        return 1;
    }
    if (strcmp(argv[1], "-c") == 0) return compress_file(argv[2], argv[3]);
    if (strcmp(argv[1], "-d") == 0) return decompress_file(argv[2], argv[3]);
    fprintf(stderr, "Unknown flag: %s (expected -c or -d)\n", argv[1]);
    return 1;
}
