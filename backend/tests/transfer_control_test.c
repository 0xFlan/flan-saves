/* Host test for the web UI's Encrypt/Decrypt jobs (transfer_control.c). From backend/tests:
 *
 *   cc -Wall -I../src/CMP -o /tmp/transfer_control_test transfer_control_test.c ../src/CMP/transfer_control.c \
 *      -lpthread && /tmp/transfer_control_test */
#include <stdio.h>
#include <string.h>

#include "transfer_control.h"

static int failed;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); failed++; } } while (0)

static int header(const char *req, uint64_t *id) { return garlic_transfer_header(req, strlen(req), id); }

static void test_header(void) {
    uint64_t id = 1;
    /* as the web UI sends it (transferHeaders and upload in ui.html), alone and between other headers */
    CHECK(header("POST /api/transfer_end HTTP/1.1\r\nX-Flan-Transfer: 0123456789abcdef\r\n\r\n", &id) == 1 && id == 0x0123456789abcdefULL);
    CHECK(header("POST /x HTTP/1.1\r\nHost: ps5:8082\r\nx-flan-transfer:\t00000000000000AB \r\nContent-Length: 3\r\n\r\nabc", &id) == 1 && id == 0xab);
    CHECK(header("GET / HTTP/1.1\r\nX-Flan-Transfer:0000000000000001", &id) == 1 && id == 1);
    /* absent, a longer name, only in the body */
    CHECK(header("GET / HTTP/1.1\r\nHost: ps5\r\n\r\n", &id) == 0 && id == 0);
    CHECK(header("GET / HTTP/1.1\r\nX-Flan-Transfer-Id: 0123456789abcdef\r\n\r\n", &id) == 0);
    CHECK(header("POST / HTTP/1.1\r\nHost: ps5\r\n\r\nX-Flan-Transfer: 0123456789abcdef\r\n", &id) == 0);
    /* not an ID */
    static const char *const BAD[] = {"", " ", "0", "0000000000000000", "0123456789abcde", "0123456789abcdef0", "0123456789abcdeg",
                                      "01234567 89abcdef"};
    for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        char req[128];
        snprintf(req, sizeof req, "GET / HTTP/1.1\r\nX-Flan-Transfer: %s\r\n\r\n", BAD[i]);
        if (header(req, &id) != -1) { printf("FAIL \"%s\" was accepted\n", BAD[i]); failed++; }
    }
    CHECK(header("GET / HTTP/1.1\r\nX-Flan-Transfer: 0000000000000001\r\nX-Flan-Transfer: 0000000000000002\r\n\r\n", &id) == -1);
    /* cut anywhere: never read past its end */
    static const char REQ[] = "GET / HTTP/1.1\r\nX-Flan-Transfer: 0123456789abcdef\r\n\r\n";
    for (size_t n = 0; n < sizeof REQ; n++) {
        char part[sizeof REQ];
        memset(part, 'f', sizeof part);
        memcpy(part, REQ, n);
        int rc = garlic_transfer_header(part, n, &id);
        CHECK(n < sizeof "GET / HTTP/1.1\r\nX-Flan-Transfer: 0123456789abcdef" - 1 ? rc != 1 : rc == 1);
    }
}

/* the ID a job was given, sent back in the header as the web UI does */
static int tagged(uint64_t job, uint64_t *id) {
    char req[128];
    snprintf(req, sizeof req, "POST /api/x HTTP/1.1\r\nX-Flan-Transfer: %016llx\r\n\r\n", (unsigned long long)job);
    return header(req, id);
}

static void test_job(void) {
    static garlic_transfer_control_t c = GARLIC_TRANSFER_INITIALIZER;
    uint64_t job = 0, id = 0, other = 0;
    /* a job that finishes */
    CHECK(garlic_transfer_begin(&c, &job) && garlic_transfer_busy(&c));
    CHECK(!garlic_transfer_begin(&c, &other));
    CHECK(tagged(job, &id) == 1 && garlic_transfer_allowed(&c, id));
    CHECK(garlic_transfer_end(&c, id, 0) && !garlic_transfer_busy(&c));
    /* a job that is cancelled: the next one can start once it is cleaned up */
    uint64_t first = job;
    CHECK(garlic_transfer_begin(&c, &job) && job != first);
    CHECK(tagged(job, &id) == 1 && garlic_transfer_cancel(&c, id) && !garlic_transfer_allowed(&c, id));
    CHECK(!garlic_transfer_begin(&c, &other));
    CHECK(garlic_transfer_end(&c, id, 1) && garlic_transfer_begin(&c, &other));
    /* a late request of the first job can't touch the one running now */
    CHECK(tagged(first, &id) == 1 && !garlic_transfer_allowed(&c, id) && !garlic_transfer_cancel(&c, id));
}

int main(void) {
    test_header();
    test_job();
    if (failed) { printf("%d failed\n", failed); return 1; }
    printf("transfer_control: ok\n");
    return 0;
}
