# Lossless Huffman File Compressor in Pure C (From Scratch)

A complete, zero-dependency lossless file compressor & decompressor in **301 lines of standard C** (`huff.c`), built from first principles for the **EmbracingLowLevel** YouTube deep dive — accompanied by a 10-page illustrated learning guide (`huffman_c_guide.pdf`).

## Real Laptop Benchmark (`gcc -O2 -Wall -Wextra`, 0 warnings)

| Test File | Original | Compressed (`.huff`) | Saved | Bits / Byte | Lossless SHA-256 |
|---|---:|---:|---:|---:|:---:|
| `empty_file` | 0 B | 14 B | 0.0% | 0.00 | Exact Match |
| `single_symbol_10k` (`"AAA..."`) | 10,000 B | 1,273 B | **87.3%** | 1.02 | Exact Match |
| `huff.c` (self-compression!) | 9,732 B | 6,811 B | **30.0%** | 5.60 | Exact Match |
| `binary_256_vals` | 8,560 B | 6,495 B | **24.1%** | 6.07 | Exact Match |
| `server_logs_200kb` | 220,920 B | 139,310 B | **36.9%** | 5.04 | Exact Match |

## Quickstart

```bash
# Compile with strict warnings
gcc -O2 -Wall -Wextra huff.c -o huff

# Compress any file (text or binary)
./huff -c huff.c huff.c.huff

# Decompress and verify 100% byte-for-byte identity
./huff -d huff.c.huff restored.c
diff huff.c restored.c

# Or run the automated 6-case SHA-256 verification suite:
python test_huff.py
```

## Binary `.huff` File Format

```text
[4 bytes]  Magic: "HUFF"
[8 bytes]  orig_size (uint64_t little-endian — exact byte count so padding bits are ignored)
[2 bytes]  unique    (uint16_t little-endian — number of unique byte symbols, 0..256)
[N * 9 B]  Frequency table: (1B symbol + 8B uint64_t freq) for each unique symbol
[payload]  Huffman bitstream packed MSB-first into 8-bit bytes
```
