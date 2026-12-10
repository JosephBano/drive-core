#include "obd_pids.h"

#include <string.h>

enum {
    SERVICE_CURRENT_DATA = 0x01,
    BLOCK = 0x20,       // PIDs por máscara
    MASK_RESPONSE = 6   // 41 <pid> + 4 bytes
};

bool obd_pid_set_has(const obd_pid_set_t *set, uint8_t pid)
{
    return set && (set->bits[pid / 8] >> (pid % 8) & 1);
}

void obd_pid_set_add(obd_pid_set_t *set, uint8_t pid)
{
    if (!set) {
        return;
    }
    set->bits[pid / 8] |= (uint8_t)(1u << (pid % 8));
}

bool obd_pid_supported(const obd_pids_t *pids, uint8_t pid)
{
    return !pids || !pids->known || obd_pid_set_has(&pids->all, pid);
}

static obd_ecu_pids_t *find_ecu(obd_pids_t *pids, uint32_t ecu)
{
    for (size_t i = 0; i < pids->ecu_count; ++i) {
        if (pids->ecus[i].ecu == ecu) {
            return &pids->ecus[i];
        }
    }
    if (pids->ecu_count == OBD_MAX_ECUS) {
        return NULL;
    }
    obd_ecu_pids_t *entry = &pids->ecus[pids->ecu_count++];
    entry->ecu = ecu;
    return entry;
}

// Lee un bloque y lo agrega. *more: alguna ECU anuncia el siguiente.
static obd_status_t read_block(const obd_transport_t *transport, uint8_t base, obd_pids_t *pids,
                               bool *more)
{
    uint8_t buffer[OBD_MAX_ECUS * MASK_RESPONSE];
    obd_reply_t replies[OBD_MAX_ECUS];
    size_t count = 0;
    *more = false;
    obd_status_t status = obd_request_all(transport, SERVICE_CURRENT_DATA, &base, 1, buffer,
                                          sizeof buffer, replies, &count);
    if (status != OBD_OK) {
        return status;
    }
    // Todas deben ser válidas antes de anotar ninguna.
    for (size_t i = 0; i < count; ++i) {
        if (replies[i].length != MASK_RESPONSE || buffer[replies[i].offset + 1] != base) {
            return OBD_ERR_MALFORMED;
        }
    }
    for (size_t i = 0; i < count; ++i) {
        obd_ecu_pids_t *entry = find_ecu(pids, replies[i].ecu);
        if (!entry) {
            return OBD_ERR_MALFORMED;
        }
        const uint8_t *mask = buffer + replies[i].offset + 2;
        for (unsigned bit = 0; bit < BLOCK; ++bit) {
            unsigned pid = base + 1u + bit;
            if (pid <= UINT8_MAX && (mask[bit / 8] & (0x80u >> (bit % 8)))) {
                obd_pid_set_add(&entry->pids, (uint8_t)pid);
                obd_pid_set_add(&pids->all, (uint8_t)pid);
                *more = *more || bit == BLOCK - 1;
            }
        }
    }
    return OBD_OK;
}

obd_status_t obd_discover_pids(const obd_transport_t *transport, obd_pids_t *pids)
{
    if (!pids) {
        return OBD_ERR_ARGUMENT;
    }
    memset(pids, 0, sizeof *pids);
    bool more = true;
    for (unsigned base = 0; more && base <= UINT8_MAX; base += BLOCK) {
        obd_status_t status = read_block(transport, (uint8_t)base, pids, &more);
        if (status != OBD_OK && base > 0) {
            return OBD_OK; // incompleto: vale lo leído
        }
        static const obd_pid_set_t none;
        if (status == OBD_OK && memcmp(&pids->all, &none, sizeof none) == 0) {
            status = OBD_ERR_MALFORMED; // una máscara vacía no dice nada
        }
        if (status != OBD_OK) {
            memset(pids, 0, sizeof *pids);
            return status;
        }
        pids->known = true;
    }
    pids->complete = true;
    return OBD_OK;
}
