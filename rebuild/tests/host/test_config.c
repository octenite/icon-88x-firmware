/* core/config: the version query and reply, and what must be ignored.
 * Expected bytes come from FINDINGS "Messages" / REFERENCE 1.4 (stock
 * reply) and the iMap trace in M0-LOG (version formula). */
#include "check.h"
#include "config.h"

static void feed3(config_parser *p, uint8_t hdr, const uint8_t g[][3], int n)
{
    for (int i = 0; i < n; i++) {
        uint8_t pk[4] = {hdr, g[i][0], g[i][1], g[i][2]};
        config_feed(p, pk);
    }
}

static const uint8_t QUERY[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x29, 0x00}, {0x01, 0x00, 0xF7}};
static const uint8_t ENTER_UPDATE[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x29, 0x00}, {0x7F, 0x7F, 0xF7}};
static const uint8_t QUERY_25X[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x25, 0x00}, {0x01, 0x00, 0xF7}};

int main(void)
{
    config_parser p;

    /* iMap's query on cable 2 (SysEx CIN 4, 4, 7) sets the request. */
    config_init(&p);
    uint8_t pk[4];
    pk[0] = 0x24; pk[1] = 0xF0; pk[2] = 0x1D; pk[3] = 0x03; config_feed(&p, pk);
    pk[0] = 0x24; pk[1] = 0x20; pk[2] = 0x29; pk[3] = 0x00; config_feed(&p, pk);
    pk[0] = 0x27; pk[1] = 0x01; pk[2] = 0x00; pk[3] = 0xF7; config_feed(&p, pk);
    CHECK(p.version_requested);
    CHECK_EQ_INT(p.state, 0);

    /* The same query on cable 1 or 0 is ignored, as stock's cable test. */
    config_init(&p);
    feed3(&p, 0x14, QUERY, 3);
    CHECK(!p.version_requested);
    config_init(&p);
    feed3(&p, 0x04, QUERY, 3);
    CHECK(!p.version_requested);

    /* Another product ID is ignored. */
    config_init(&p);
    feed3(&p, 0x24, QUERY_25X, 3);
    CHECK(!p.version_requested);

    /* Enter update mode, as stock matches it: any cable (0 and 2 here), the
     * final F7 not checked. It never sets the version request. */
    config_init(&p);
    feed3(&p, 0x24, ENTER_UPDATE, 3);
    CHECK(p.update_requested);
    CHECK(!p.version_requested);
    CHECK_EQ_INT(p.state, 0);
    config_init(&p);
    feed3(&p, 0x04, ENTER_UPDATE, 3);
    CHECK(p.update_requested);
    {
        static const uint8_t NO_F7[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x29, 0x00}, {0x7F, 0x7F, 0x00}};
        config_init(&p);
        feed3(&p, 0x04, NO_F7, 3);
        CHECK(p.update_requested);
    }

    /* Near misses never request an update: wrong product, one 7F, no
     * header, 7F 7F as the second group, the query itself. */
    {
        static const uint8_t WRONG_PRODUCT[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x25, 0x00}, {0x7F, 0x7F, 0xF7}};
        static const uint8_t ONE_7F[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x29, 0x00}, {0x7F, 0x7E, 0xF7}};
        static const uint8_t NO_HEADER[2][3] = {{0x20, 0x29, 0x00}, {0x7F, 0x7F, 0xF7}};
        static const uint8_t EARLY[2][3] = {{0xF0, 0x1D, 0x03}, {0x7F, 0x7F, 0xF7}};
        config_init(&p);
        feed3(&p, 0x24, WRONG_PRODUCT, 3);
        CHECK(!p.update_requested);
        feed3(&p, 0x24, ONE_7F, 3);
        CHECK(!p.update_requested);
        feed3(&p, 0x24, NO_HEADER, 2);
        CHECK(!p.update_requested);
        feed3(&p, 0x24, EARLY, 2);
        CHECK(!p.update_requested);
        feed3(&p, 0x24, QUERY, 3);
        CHECK(!p.update_requested);
        CHECK(p.version_requested);
    }

    /* A header restarts matching from any state. */
    config_init(&p);
    feed3(&p, 0x24, QUERY, 2);
    feed3(&p, 0x24, QUERY, 3);
    CHECK(p.version_requested);

    /* The rebuild's class 0x10 (DEBOUNCE-DESIGN DB3): set and read the
     * release debounce, cable 2 only; never a version or update request. */
    {
        static const uint8_t SET12[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x29, 0x10}, {0x03, 0x0C, 0xF7}};
        static const uint8_t SET0[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x29, 0x10}, {0x03, 0x00, 0xF7}};
        static const uint8_t READ[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x29, 0x10}, {0x02, 0x00, 0xF7}};
        static const uint8_t SET_NO_F7[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x29, 0x10}, {0x03, 0x0C, 0x00}};
        static const uint8_t SET_STATUS[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x29, 0x10}, {0x03, 0xF7, 0xF7}};
        static const uint8_t SET_STOCK_CLASS[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x29, 0x00}, {0x03, 0x0C, 0xF7}};
        static const uint8_t SET_OTHER_PRODUCT[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x25, 0x10}, {0x03, 0x0C, 0xF7}};
        static const uint8_t UPDATE_IN_OURS[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x29, 0x10}, {0x7F, 0x7F, 0xF7}};
        static const uint8_t VERSION_IN_OURS[3][3] = {{0xF0, 0x1D, 0x03}, {0x20, 0x29, 0x10}, {0x01, 0x00, 0xF7}};

        config_init(&p);
        feed3(&p, 0x24, SET12, 3);
        CHECK(p.debounce_set_requested);
        CHECK_EQ_INT(p.debounce_value, 12);
        CHECK(!p.debounce_query_requested && !p.version_requested && !p.update_requested);
        CHECK_EQ_INT(p.state, 0);
        config_init(&p);
        feed3(&p, 0x24, SET0, 3);
        CHECK(p.debounce_set_requested);
        CHECK_EQ_INT(p.debounce_value, 0);
        config_init(&p);
        feed3(&p, 0x24, READ, 3);
        CHECK(p.debounce_query_requested && !p.debounce_set_requested);

        /* Cable 0 and 1 are ignored. */
        config_init(&p);
        feed3(&p, 0x04, SET12, 3);
        feed3(&p, 0x14, SET12, 3);
        feed3(&p, 0x04, READ, 3);
        CHECK(!p.debounce_set_requested && !p.debounce_query_requested);

        /* Near misses: no F7, a status byte as the value, stock's class,
         * another product. */
        config_init(&p);
        feed3(&p, 0x24, SET_NO_F7, 3);
        feed3(&p, 0x24, SET_STATUS, 3);
        feed3(&p, 0x24, SET_STOCK_CLASS, 3);
        feed3(&p, 0x24, SET_OTHER_PRODUCT, 3);
        CHECK(!p.debounce_set_requested && !p.debounce_query_requested);
        CHECK(!p.version_requested && !p.update_requested);

        /* Stock's tails inside our class do nothing: no update, no version. */
        config_init(&p);
        feed3(&p, 0x24, UPDATE_IN_OURS, 3);
        feed3(&p, 0x04, UPDATE_IN_OURS, 3);
        CHECK(!p.update_requested);
        CHECK(!p.debounce_set_requested && !p.debounce_query_requested);
        feed3(&p, 0x24, VERSION_IN_OURS, 3);
        CHECK(!p.version_requested);
        CHECK(!p.debounce_set_requested && !p.debounce_query_requested);

        /* The reply: F0 1D 03 20 29 10 02 tt F7, SysEx packets on cable 2. */
        uint8_t r[3][4];
        static const uint8_t want[3][4] = {{0x24, 0xF0, 0x1D, 0x03}, {0x24, 0x20, 0x29, 0x10}, {0x27, 0x02, 0x0C, 0xF7}};
        config_debounce_reply(12, r);
        CHECK_MEM(r, want, sizeof want);
    }

    /* Stock's reply for 1.06 (REFERENCE 1.4): 29 F0 1D 03 / 29 20 29 00 /
     * 29 01 01 00 / 29 06 00 F7. */
    uint8_t out[4][4];
    static const uint8_t v106[4] = {0x01, 0x00, 0x06, 0x00};
    static const uint8_t stock[4][4] = {
        {0x29, 0xF0, 0x1D, 0x03}, {0x29, 0x20, 0x29, 0x00}, {0x29, 0x01, 0x01, 0x00}, {0x29, 0x06, 0x00, 0xF7}};
    config_version_reply(v106, out);
    CHECK_MEM(out, stock, sizeof stock);

    /* D6: the rebuild reports 1.07; iMap computes b7 + b8/10 + b9/100 + b10/1000. */
    config_version_reply(config_rebuild_version, out);
    const uint8_t *v = config_rebuild_version;
    CHECK_EQ_INT(out[2][2], v[0]);
    CHECK_EQ_INT(out[3][1], v[2]);
    int thousandths = v[0] * 1000 + v[1] * 100 + v[2] * 10 + v[3];
    CHECK_EQ_INT(thousandths, 1070);
    CHECK(thousandths != 1060); /* must differ from the manifest's 1.06 */
    CHECK(thousandths != 0);    /* iMap's post-upload check needs non-zero */
    CHECK_DONE();
}
