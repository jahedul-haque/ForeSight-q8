#include "prompt_builder.h"
#include <stdio.h>
#include <string.h>

const char *prompt_builder_dtc_reference(const char *code_or_prompt) {
    if (strstr(code_or_prompt, "P0300")) {
        return "P0300: Random or multiple-cylinder misfire detected. Check freeze-frame data and companion codes.";
    }
    if (strstr(code_or_prompt, "P0117")) {
        return "P0117: Engine coolant temperature sensor circuit low input voltage. Check the connector and wiring.";
    }
    return NULL;
}

int prompt_builder_create(const telemetry_packet_t *telem, char *out_prompt, size_t max_len) {
    if (!telem || !out_prompt || max_len == 0) return -1;

    char code[6] = {0};
    if (telem->flags & TELEM_FLAG_DTC_ACTIVE) {
        for (size_t i = 0; i < sizeof(code) - 1; ++i) {
            char ch = telem->dtc_primary[i];
            if ((ch < 'A' || ch > 'Z') && (ch < '0' || ch > '9')) break;
            code[i] = ch;
        }
    }

    const char *reference = prompt_builder_dtc_reference(code);
    return snprintf(out_prompt, max_len,
        "Explain the DTC in two short sentences: its reference meaning and one check. "
        "A single snapshot cannot confirm a cause.\n"
        "Reference: %s\n"
        "Source: %s. DTC: %s. Speed: %u km/h. Engine: %u rpm. "
        "Coolant reading: %d C. Engine load: %u percent.",
        reference ? reference : "No verified code definition available.",
        (telem->flags & TELEM_FLAG_SIM_ACTIVE) ? "bench simulation" : "bridge",
        code[0] ? code : "none reported", telem->speed_kph, telem->rpm,
        telem->coolant_temp_c, telem->engine_load_pct);
}
