// A firmware update over CAN in which a frame of the master gets lost: the lost part is sent again, and the update
// still finishes. Both ends are the CANopenNode code of the boards, with the boards' settings.
#include <cstring>
#include <deque>
#include <set>
#include <vector>
#define OD_DEFINITION // the types of an object dictionary, as in OD.c
#include "301/CO_SDOclient.h"
#include "301/CO_SDOserver.h"
#include "test_harness.h"

// What CANopenNode wants from a CAN driver.
struct End {
    CO_CANmodule_t can;
    CO_CANtx_t tx;
    void *object;
    void (*receive)(void *object, void *message);
    std::deque<CO_CANrxMsg_t> sent; // not yet at the other end
};
static End master, node;
static End &endOf(CO_CANmodule_t *can) { return can == &master.can ? master : node; }

static std::set<int> s_lost; // the master's frames that never arrive, counted from 1
static int s_frame;

CO_ReturnError_t CO_CANrxBufferInit(CO_CANmodule_t *can, uint16_t, uint16_t, uint16_t, bool_t, void *object,
                                    void (*receive)(void *, void *))
{
    endOf(can).object = object;
    endOf(can).receive = receive;
    return CO_ERROR_NO;
}

CO_CANtx_t *CO_CANtxBufferInit(CO_CANmodule_t *can, uint16_t, uint16_t, bool_t, uint8_t length, bool_t)
{
    endOf(can).tx = CO_CANtx_t();
    endOf(can).tx.DLC = length;
    return &endOf(can).tx;
}

CO_ReturnError_t CO_CANsend(CO_CANmodule_t *can, CO_CANtx_t *tx)
{
    CO_CANrxMsg_t message = CO_CANrxMsg_t();
    message.DLC = tx->DLC;
    memcpy(message.data, tx->data, 8);
    if (can == &node.can || s_lost.count(++s_frame) == 0) endOf(can).sent.push_back(message);
    return CO_ERROR_NO;
}

static void deliver(End &from, End &to)
{
    if (from.sent.empty()) return;
    CO_CANrxMsg_t message = from.sent.front();
    from.sent.pop_front();
    to.receive(to.object, &message);
}

static std::vector<uint8_t> s_image, s_written;

static ODR_t writeImage(OD_stream_t *, const void *buf, OD_size_t count, OD_size_t *countWritten)
{
    const uint8_t *bytes = static_cast<const uint8_t *>(buf);
    s_written.insert(s_written.end(), bytes, bytes + count);
    *countWritten = count;
    return s_written.size() < s_image.size() ? ODR_PARTIAL : ODR_OK;
}

// The image goes to node 11 the way CANopenModule sends it, without the frames `lost`.
static bool update(const std::set<int> &lost)
{
    static uint8_t subs = 3, id = 11;
    static uint32_t toNode = CO_CAN_ID_SDO_CLI + 11, fromNode = CO_CAN_ID_SDO_SRV + 11;
    static OD_obj_record_t par[] = {{&subs, 0, ODA_SDO_R, 1}, {&toNode, 1, ODA_SDO_RW, 4},
                                    {&fromNode, 2, ODA_SDO_RW, 4}, {&id, 3, ODA_SDO_RW, 1}};
    static OD_entry_t clientEntry = {0x1280, 4, ODT_REC, par, nullptr};
    static OD_obj_var_t data = {nullptr, ODA_SDO_RW, 0};
    static OD_extension_t extension = {nullptr, OD_readOriginal, writeImage, {0}};
    static OD_entry_t list[] = {{0x2F00, 1, ODT_VAR, &data, &extension}};
    static OD_t od = {1, list};
    static CO_SDOclient_t client;
    static CO_SDOserver_t server;

    master.sent.clear();
    node.sent.clear();
    s_written.clear();
    s_lost = lost;
    s_frame = 0;
    CHECK(CO_SDOserver_init(&server, &od, nullptr, 11, 5000, &node.can, 0, &node.can, 0, nullptr) == CO_ERROR_NO);
    CHECK(CO_SDOclient_init(&client, nullptr, &clientEntry, 0, &master.can, 0, &master.can, 0, nullptr) == CO_ERROR_NO);
    CO_SDOclientDownloadInitiate(&client, 0x2F00, 0, s_image.size(), 15000, true);

    size_t filled = 0, transferred = 0;
    CO_SDO_return_t ret = CO_SDO_RT_waitingResponse;
    for (int ms = 0; ret > 0 && ms < 60000; ++ms) {
        filled += CO_SDOclientDownloadBufWrite(&client, s_image.data() + filled, s_image.size() - filled);
        for (int before = -1; before != s_frame && ret > 0;) { // until it waits for an answer or for more bytes
            before = s_frame;
            ret = CO_SDOclientDownload(&client, 1000, false, filled < s_image.size(), nullptr, &transferred, nullptr);
        }
        for (int i = 0; i < 4; ++i) { // 500 kbit/s carry about four frames in a millisecond
            deliver(master, node);
            CO_SDOserver_process(&server, true, 250, nullptr);
        }
        deliver(node, master);
    }
    return ret == CO_SDO_RT_ok_communicationEnd && transferred == s_image.size() && s_written == s_image;
}

int main()
{
    // Two full blocks of 127 segments and one of 15, whose last segment has only 2 bytes.
    for (int i = 0; i < 2 * 127 * 7 + 100; ++i) s_image.push_back(uint8_t(i ^ (i >> 8)));
    CHECK(update({}));
    CHECK(s_frame == 1 + 2 * 127 + 15 + 1); // the request, the segments, the end
    for (int frame = 2; frame <= 1 + 2 * 127 + 15; ++frame) CHECK(update({frame}));
    CHECK(update({60, 129, 200, 330})); // 129 is the first frame after the block that lost its 59th segment
    FINISH("sdo_block");
}
