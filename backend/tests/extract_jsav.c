/* Host-only fixture tool: decodes an ASAV container to its JSAV plaintext. */
#include "../src/CMP/second_layer.c"
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "usage: %s <asav_in> <jsav_out>\n", argv[0]); return 2; }
    buffer_t f = {0};
    if (read_file(argv[1], &f) < 0) { fprintf(stderr, "cannot read %s\n", argv[1]); return 1; }
    decoded_t d;
    if (decode_inner(f.data, f.size, &d) < 0) { fprintf(stderr, "decode failed\n"); return 1; }
    FILE *o = fopen(argv[2], "wb");
    if (!o) { fprintf(stderr, "cannot write %s\n", argv[2]); return 1; }
    if (d.plaintext.size) fwrite(d.plaintext.data, 1, d.plaintext.size, o);
    fclose(o);
    printf("%s -> %s (%zu bytes)\n", argv[1], argv[2], d.plaintext.size);
    return 0;
}
