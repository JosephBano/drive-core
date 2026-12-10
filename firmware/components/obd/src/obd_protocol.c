#include "obd.h"

#include <string.h>

static const struct {
    const char *id;
    const char *label;
} PROTOCOLS[] = {
    [OBD_PROTOCOL_UNKNOWN] = {NULL, "?"},
    [OBD_PROTOCOL_J1850_PWM] = {"sae-j1850-pwm", "PWM"},
    [OBD_PROTOCOL_J1850_VPW] = {"sae-j1850-vpw", "VPW"},
    [OBD_PROTOCOL_ISO9141_2] = {"iso9141-2", "9141"},
    [OBD_PROTOCOL_ISO14230_4_KWP_5BAUD] = {"iso14230-4-kwp-5baud", "KWP5"},
    [OBD_PROTOCOL_ISO14230_4_KWP_FAST] = {"iso14230-4-kwp-fast", "KWPF"},
    [OBD_PROTOCOL_ISO15765_4_CAN_11_500] = {"iso15765-4-can-11-500", "CAN11"},
    [OBD_PROTOCOL_ISO15765_4_CAN_29_500] = {"iso15765-4-can-29-500", "CAN29"},
    [OBD_PROTOCOL_ISO15765_4_CAN_11_250] = {"iso15765-4-can-11-250", "CAN11"},
    [OBD_PROTOCOL_ISO15765_4_CAN_29_250] = {"iso15765-4-can-29-250", "CAN29"},
    [OBD_PROTOCOL_SAE_J1939] = {"sae-j1939", "J1939"},
    [OBD_PROTOCOL_USER1_CAN] = {"user1-can", "USR1"},
    [OBD_PROTOCOL_USER2_CAN] = {"user2-can", "USR2"},
};

const char *obd_protocol_id(obd_protocol_t protocol)
{
    return (unsigned)protocol <= OBD_PROTOCOL_USER2_CAN ? PROTOCOLS[protocol].id : NULL;
}

const char *obd_protocol_label(obd_protocol_t protocol)
{
    return (unsigned)protocol <= OBD_PROTOCOL_USER2_CAN ? PROTOCOLS[protocol].label : "?";
}

obd_protocol_t obd_protocol_from_id(const char *id)
{
    for (int p = OBD_PROTOCOL_UNKNOWN + 1; id && p <= OBD_PROTOCOL_USER2_CAN; ++p) {
        if (strcmp(PROTOCOLS[p].id, id) == 0) {
            return (obd_protocol_t)p;
        }
    }
    return OBD_PROTOCOL_UNKNOWN;
}
