/* Main-loop wait budget for a busy CDC: see txpace.h. No HAL. */
#include "txpace.h"

static uint32_t used, refused;

void txpace_pass(void) { used = 0; }
uint32_t txpace_allow_ms(void) { return used >= TXPACE_PASS_MS ? 0u : TXPACE_PASS_MS - used; }
void txpace_spent_ms(uint32_t ms) { used = used + ms > TXPACE_PASS_MS ? TXPACE_PASS_MS : used + ms; }
uint32_t txpace_refused(void) { return refused; }
void txpace_refuse(void) { refused++; }
