// RoutingTable.cpp — Data-driven routing table, built at boot.
// See RoutingTable.h for the design rationale.
#include "RoutingTable.h"
#include <Preferences.h>
#include <PinConfig.h>

#include "../config/RuntimeConfig.h"
#include "esp_log.h"

static const char* TAG = "routing";

namespace UC2 {

// Static storage
RouteEntry RoutingTable::table[MAX_ROUTES];
uint8_t    RoutingTable::count = 0;

// ============================================================================
// Default node-id map for master routing.
// Keyed by (Type, logicalId) — easy to grep and update.
// ============================================================================
struct DefaultNodeMap {
    RouteEntry::Type type;
    uint8_t logicalId;
    uint8_t nodeId;
    uint8_t subAxis;
};

// Master: for each logical device, which CAN node-id and sub-axis to use
// when the device doesn't have local pins.
static const DefaultNodeMap s_defaultNodes[] = {
    // Motors: stepperid 0=A, 1=X, 2=Y, 3=Z
    { RouteEntry::MOTOR, 0, 0, 0 },  // nodeId filled from pinConfig at runtime
    { RouteEntry::MOTOR, 1, 0, 0 },
    { RouteEntry::MOTOR, 2, 0, 0 },
    { RouteEntry::MOTOR, 3, 0, 0 },
    // Lasers: channels 0-3
    { RouteEntry::LASER, 0, 0, 0 },
    { RouteEntry::LASER, 1, 0, 0 },
    { RouteEntry::LASER, 2, 0, 0 },
    { RouteEntry::LASER, 3, 0, 0 },
    // LED: single logical LED array
    { RouteEntry::LED, 0, 0, 0 },
    // Galvo
    { RouteEntry::GALVO, 0, 0, 0 },
    // Home: axes 0-3 (same mapping as motor)
    { RouteEntry::HOME, 0, 0, 0 },
    { RouteEntry::HOME, 1, 0, 0 },
    { RouteEntry::HOME, 2, 0, 0 },
    { RouteEntry::HOME, 3, 0, 0 },
    // TMC: axes 0-3
    { RouteEntry::TMC, 0, 0, 0 },
    { RouteEntry::TMC, 1, 0, 0 },
    { RouteEntry::TMC, 2, 0, 0 },
    { RouteEntry::TMC, 3, 0, 0 },
};

// Helper: resolve default CAN node-id from pinConfig for a given type+logicalId
static uint8_t resolveDefaultNodeId(RouteEntry::Type type, uint8_t logicalId) {
    switch (type) {
        case RouteEntry::MOTOR:
        case RouteEntry::HOME:
        case RouteEntry::TMC:
            switch (logicalId) {
                case 0: return pinConfig.CAN_ID_MOT_A;
                case 1: return pinConfig.CAN_ID_MOT_X;
                case 2: return pinConfig.CAN_ID_MOT_Y;
                case 3: return pinConfig.CAN_ID_MOT_Z;
                default: return pinConfig.CAN_ID_MOT_X;
            }
        case RouteEntry::LASER:
            // Use the per-channel node ID array — allows multiple channels on the same node.
            if (logicalId < 4) return pinConfig.CAN_NODE_LASER[logicalId];
            return pinConfig.CAN_NODE_LASER[0];
        case RouteEntry::LED:
            return pinConfig.CAN_ID_LED_0;
        case RouteEntry::GALVO:
            return pinConfig.CAN_ID_GALVO_0;
        default:
            return 10;
    }
}

// Helper: check if a motor axis has local pins configured
static bool hasLocalMotorPin(uint8_t logicalId) {
    switch (logicalId) {
        case 0: return pinConfig.MOTOR_A_STEP >= 0;
        case 1: return pinConfig.MOTOR_X_STEP >= 0;
        case 2: return pinConfig.MOTOR_Y_STEP >= 0;
        case 3: return pinConfig.MOTOR_Z_STEP >= 0;
        default: return false;
    }
}

// Helper: check if a laser channel has local pins configured
static bool hasLocalLaserPin(uint8_t logicalId) {
    switch (logicalId) {
        case 0: return pinConfig.LASER_0 >= 0;
        case 1: return pinConfig.LASER_1 >= 0;
        case 2: return pinConfig.LASER_2 >= 0;
        case 3: return pinConfig.LASER_3 >= 0;
        case 4: return pinConfig.LASER_4 >= 0;
        default: return false;
    }
}

// Helper: check if LED has local pins configured
static bool hasLocalLedPin() {
    return pinConfig.LED_PIN >= 0 && pinConfig.LED_COUNT > 0;
}

// Helper: check if galvo has local pins configured
static bool hasLocalGalvoPin() {
    return pinConfig.galvo_cs != 0xFF && pinConfig.galvo_cs != 0;
}

// ============================================================================
// buildDefault() — construct the routing table from pinConfig + runtimeConfig
//
// Priority: explicit ROUTE_* override in PinConfig (-1 = infer from canRole + pins)
// ============================================================================

// Resolve a single device route: use PinConfig override if >= 0, else infer.
static void resolveRoute(RouteEntry::Type type, uint8_t logicalId,
                         int8_t override_val, bool hasLocalPin) {
    if (override_val >= 0) {
        // Explicit override from PinConfig
        RouteEntry::Where w = static_cast<RouteEntry::Where>(override_val);
        uint8_t nid = (w == RouteEntry::REMOTE) ? resolveDefaultNodeId(type, logicalId) : 0;
        log_i("Applying explicit route override: type=%d id=%d -> %d (node 0x%02X)",
              int(type), int(logicalId), int(w), int(nid));
        RoutingTable::set(type, logicalId, w, nid, logicalId);
        return;
    }

    // Infer from canRole + pins (legacy behaviour)
    switch (runtimeConfig.canRole) {
        log_i("Inferring route for type=%d id=%d: canRole=%d hasLocalPin=%d",
              int(type), int(logicalId), int(runtimeConfig.canRole), int(hasLocalPin));
    case NodeRole::STANDALONE:
    case NodeRole::CAN_SLAVE:
        RoutingTable::set(type, logicalId,
            hasLocalPin ? RouteEntry::LOCAL : RouteEntry::OFF);
        break;
    case NodeRole::CAN_MASTER:
        if (hasLocalPin) {
            RoutingTable::set(type, logicalId, RouteEntry::LOCAL);
        } else {
            uint8_t nid = resolveDefaultNodeId(type, logicalId);
            RoutingTable::set(type, logicalId, RouteEntry::REMOTE, nid, logicalId);
        }
        break;
    }
}

void RoutingTable::buildDefault() {
    count = 0;

    // Motors, Home, TMC — per axis
    for (uint8_t ax = 0; ax < 4; ax++) {
        bool hasPin = hasLocalMotorPin(ax);
        resolveRoute(RouteEntry::MOTOR, ax, pinConfig.ROUTE_MOTOR[ax], hasPin);
        // Home/TMC follow motor override unless they have their own
        int8_t homeOv = (pinConfig.ROUTE_HOME[ax] >= 0)
                        ? pinConfig.ROUTE_HOME[ax] : pinConfig.ROUTE_MOTOR[ax];
        int8_t tmcOv  = (pinConfig.ROUTE_TMC[ax] >= 0)
                        ? pinConfig.ROUTE_TMC[ax]  : pinConfig.ROUTE_MOTOR[ax];
        resolveRoute(RouteEntry::HOME, ax, homeOv, hasPin);
        resolveRoute(RouteEntry::TMC,  ax, tmcOv,  hasPin);
    }

    // Lasers — node ID and sub-axis can be configured independently per channel
    // via PinConfig.CAN_NODE_LASER[ch] and PinConfig.CAN_SUBAXIS_LASER[ch].
    // This allows multiple logical channels to share one CAN node (e.g. all
    // four channels on node 0x14 with sub-axes 0-3) or to be spread across
    // multiple nodes (e.g. two nodes each with two channels).
    for (uint8_t ch = 0; ch < 4; ch++) {
        int8_t override_val = pinConfig.ROUTE_LASER[ch];
        bool   hasPin       = hasLocalLaserPin(ch);
        uint8_t nid         = pinConfig.CAN_NODE_LASER[ch];
        uint8_t sub         = (uint8_t)pinConfig.CAN_SUBAXIS_LASER[ch];

        if (override_val >= 0) {
            // Explicit route override from PinConfig
            RouteEntry::Where w = static_cast<RouteEntry::Where>(override_val);
            uint8_t resolvedNid = (w == RouteEntry::REMOTE) ? nid : 0;
            log_i("Laser ch%d: explicit route=%d node=0x%02X subAxis=%d",
                  ch, int(w), resolvedNid, sub);
            RoutingTable::set(RouteEntry::LASER, ch, w, resolvedNid, sub);
        } else {
            // Infer from canRole + local pin availability
            switch (runtimeConfig.canRole) {
            case NodeRole::STANDALONE:
            case NodeRole::CAN_SLAVE:
                RoutingTable::set(RouteEntry::LASER, ch,
                    hasPin ? RouteEntry::LOCAL : RouteEntry::OFF, 0, sub);
                break;
            case NodeRole::CAN_MASTER:
                if (hasPin) {
                    RoutingTable::set(RouteEntry::LASER, ch, RouteEntry::LOCAL, 0, sub);
                } else {
                    log_i("Laser ch%d: inferred REMOTE node=0x%02X subAxis=%d", ch, nid, sub);
                    RoutingTable::set(RouteEntry::LASER, ch, RouteEntry::REMOTE, nid, sub);
                }
                break;
            }
        }
    }

    // Laser channel 4 — single extra channel for an illumination/satellite
    // board that exposes one PWM. Routing fields live in standalone members
    // (ROUTE_LASER_4 / CAN_NODE_LASER_4 / CAN_SUBAXIS_LASER_4) so that
    // existing PinConfigs declaring `int8_t ROUTE_LASER[4]` keep compiling.
    {
        uint8_t ch        = 4;
        int8_t  ov4       = pinConfig.ROUTE_LASER_4;
        bool    hasPin4   = hasLocalLaserPin(4);
        uint8_t nid4      = pinConfig.CAN_NODE_LASER_4;
        uint8_t sub4      = (uint8_t)pinConfig.CAN_SUBAXIS_LASER_4;

        if (ov4 >= 0) {
            RouteEntry::Where w = static_cast<RouteEntry::Where>(ov4);
            uint8_t resolvedNid = (w == RouteEntry::REMOTE) ? nid4 : 0;
            log_i("Laser ch%d: explicit route=%d node=0x%02X subAxis=%d",
                  ch, int(w), resolvedNid, sub4);
            RoutingTable::set(RouteEntry::LASER, ch, w, resolvedNid, sub4);
        } else {
            switch (runtimeConfig.canRole) {
            case NodeRole::STANDALONE:
            case NodeRole::CAN_SLAVE:
                RoutingTable::set(RouteEntry::LASER, ch,
                    hasPin4 ? RouteEntry::LOCAL : RouteEntry::OFF, 0, sub4);
                break;
            case NodeRole::CAN_MASTER:
                if (hasPin4) {
                    RoutingTable::set(RouteEntry::LASER, ch, RouteEntry::LOCAL, 0, sub4);
                } else {
                    log_i("Laser ch%d: inferred REMOTE node=0x%02X subAxis=%d",
                          ch, nid4, sub4);
                    RoutingTable::set(RouteEntry::LASER, ch, RouteEntry::REMOTE, nid4, sub4);
                }
                break;
            }
        }
    }

    // LED
    resolveRoute(RouteEntry::LED, 0, pinConfig.ROUTE_LED, hasLocalLedPin());

    // Galvo
    resolveRoute(RouteEntry::GALVO, 0, pinConfig.ROUTE_GALVO, hasLocalGalvoPin());
}

// ============================================================================
// Persisted route overrides (/route_set with "persist":1)
// Stored as one blob of RouteEntry structs in NVS namespace "UC2routes".
// ============================================================================
static const char*       ROUTES_NS     = "UC2routes";
static constexpr uint8_t MAX_PERSISTED = 32;

static uint8_t loadPersisted(RouteEntry* out) {
    Preferences p;
    if (!p.begin(ROUTES_NS, true)) return 0;      // namespace does not exist yet
    size_t len = p.getBytesLength("routes");
    uint8_t n = 0;
    if (len > 0 && len % sizeof(RouteEntry) == 0 && len <= MAX_PERSISTED * sizeof(RouteEntry)) {
        p.getBytes("routes", out, len);
        n = (uint8_t)(len / sizeof(RouteEntry));
    }
    p.end();
    return n;
}

void RoutingTable::applyNvsOverrides() {
    RouteEntry saved[MAX_PERSISTED];
    uint8_t n = loadPersisted(saved);
    for (uint8_t i = 0; i < n; i++)
        set(saved[i].type, saved[i].logicalId, saved[i].where, saved[i].nodeId, saved[i].subAxis);
    if (n) log_i("Applied %u persisted route(s) from NVS", n);
}

bool RoutingTable::persist(RouteEntry::Type t, uint8_t logicalId,
                           RouteEntry::Where w, uint8_t nodeId, uint8_t subAxis) {
    RouteEntry saved[MAX_PERSISTED];
    uint8_t n = loadPersisted(saved);
    int idx = -1;
    for (uint8_t i = 0; i < n; i++)
        if (saved[i].type == t && saved[i].logicalId == logicalId) idx = i;
    if (idx < 0) {
        if (n >= MAX_PERSISTED) { log_e("Too many persisted routes"); return false; }
        idx = n++;
    }
    saved[idx] = { t, logicalId, w, nodeId, subAxis };
    Preferences p;
    if (!p.begin(ROUTES_NS, false)) return false;
    bool ok = p.putBytes("routes", saved, n * sizeof(RouteEntry)) == n * sizeof(RouteEntry);
    p.end();
    return ok;
}

void RoutingTable::resetToDefaults() {
    Preferences p;
    if (p.begin(ROUTES_NS, false)) { p.clear(); p.end(); }
    count = 0;
    buildDefault();
}

// ============================================================================
// find() — lookup a route by type + logicalId
// ============================================================================
const RouteEntry* RoutingTable::find(RouteEntry::Type t, uint8_t logicalId) {
    for (uint8_t i = 0; i < count; i++) {
        if (table[i].type == t && table[i].logicalId == logicalId)
            return &table[i];
    }
    return nullptr;
}

// Forward declarations for logging helpers
static const char* typeToStr(RouteEntry::Type t);
static const char* whereToStr(RouteEntry::Where w);

// ============================================================================
// set() — insert or update a route entry
// ============================================================================
void RoutingTable::set(RouteEntry::Type t, uint8_t logicalId,
                       RouteEntry::Where w, uint8_t nodeId, uint8_t subAxis) {
    // Try to update existing entry
    for (uint8_t i = 0; i < count; i++) {
        if (table[i].type == t && table[i].logicalId == logicalId) {
            log_i("Updating route: type=%d id=%d -> %d (node 0x%02X axis %d)",
                  int(t), int(logicalId), int(w), int(nodeId), int(subAxis));
            table[i].where   = w;
            table[i].nodeId  = nodeId;
            table[i].subAxis = subAxis;
            return;
        }
    }
    // Insert new entry
    if (count < MAX_ROUTES) {
        table[count] = { t, logicalId, w, nodeId, subAxis };
        count++;
    } else {
        log_e("RoutingTable overflow: cannot add type=%d id=%d", int(t), int(logicalId));
    }
}

// ============================================================================
// toJson() — dump entire table as {"routes":[...]}
// ============================================================================
static const char* typeToStr(RouteEntry::Type t) {
    switch (t) {
        case RouteEntry::MOTOR: return "motor";
        case RouteEntry::LASER: return "laser";
        case RouteEntry::LED:   return "led";
        case RouteEntry::GALVO: return "galvo";
        case RouteEntry::HOME:  return "home";
        case RouteEntry::TMC:   return "tmc";
        case RouteEntry::DAC:   return "dac";
        case RouteEntry::AIN:   return "ain";
        case RouteEntry::DIN:   return "din";
        default:                return "?";
    }
}

static const char* whereToStr(RouteEntry::Where w) {
    switch (w) {
        case RouteEntry::LOCAL:    return "local";
        case RouteEntry::REMOTE:   return "remote";
        case RouteEntry::OFF: return "disabled";
        default:                   return "?";
    }
}

cJSON* RoutingTable::toJson() {
    RouteEntry saved[MAX_PERSISTED];
    const uint8_t nSaved = loadPersisted(saved);
    cJSON* body = cJSON_CreateObject();
    cJSON* arr = cJSON_AddArrayToObject(body, "routes");
    for (uint8_t i = 0; i < count; i++) {
        cJSON* obj = cJSON_CreateObject();
        cJSON_AddStringToObject(obj, "type",  typeToStr(table[i].type));
        cJSON_AddNumberToObject(obj, "id",    table[i].logicalId);
        cJSON_AddStringToObject(obj, "where", whereToStr(table[i].where));
        if (table[i].where == RouteEntry::REMOTE) {
            cJSON_AddNumberToObject(obj, "nodeId",  table[i].nodeId);
            cJSON_AddNumberToObject(obj, "subAxis", table[i].subAxis);
        }
        for (uint8_t k = 0; k < nSaved; k++)
            if (saved[k].type == table[i].type && saved[k].logicalId == table[i].logicalId)
                cJSON_AddBoolToObject(obj, "saved", true);
        cJSON_AddItemToArray(arr, obj);
    }
    return body;
}

// ============================================================================
// logAll() — boot diagnostic dump
// ============================================================================
void RoutingTable::logAll() {
    log_i("Routing table dump (%d entries):", count);
    for (uint8_t i = 0; i < count; i++) {
        const RouteEntry& e = table[i];
        if (e.where == RouteEntry::REMOTE) {
            log_i("  %-6s %d -> %s (node 0x%02X subAxis %d)",
                     typeToStr(e.type), e.logicalId, whereToStr(e.where),
                     e.nodeId, e.subAxis);
        } else {
            log_i("  %-6s %d -> %s",
                     typeToStr(e.type), e.logicalId, whereToStr(e.where));
        }
    }
}

} // namespace UC2
