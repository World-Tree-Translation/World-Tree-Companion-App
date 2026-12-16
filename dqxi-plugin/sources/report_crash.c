#include <3ds.h>
#include <stdio.h>
#include "report_crash.h"
#include "json_out.h"
#include "memscan.h"

#define CODE_WORDS   16
#define STACK_WORDS  64

static void write_words(TextBuf *o, const char *key, u32 from, u32 count)
{
    u32 i, v;
    bool ok;

    TextBuf_Printf(o, "  \"%s\": {\"from\": \"0x%08lX\", \"words\": [", key, from);
    for (i = 0; i < count; ++i) {
        v = 0;
        ok = MemScan_Read32(from + i * 4, &v);
        if (i) TextBuf_Printf(o, ", ");
        if (ok) TextBuf_Printf(o, "\"0x%08lX\"", v);
        else TextBuf_Printf(o, "\"????????\"");
    }
    TextBuf_Printf(o, "]},\n");
}

void ReportCrash_Keys(TextBuf *o, const CrashSnapshot *c)
{
    TextBuf_Printf(o, "  \"crash\": true,\n");
    TextBuf_Printf(o, "  \"fault_kind\": \"%s\",\n", c->type);
    TextBuf_Printf(o, "  \"zone_pc\": \"%s\",\n", c->zonePc);
    if (c->symbolPc[0]) TextBuf_Printf(o, "  \"symbol_pc\": \"%s\",\n", c->symbolPc);
    // fault_addr is the tap's name for the faulting address; far/fsr/cpsr keep the ARM names the
    // text report uses, so the two files read the same way.
    TextBuf_Printf(o, "  \"fault_addr\": \"0x%08lX\",\n  \"zone_far\": \"%s\",\n", c->far, c->zoneFar);
    if (c->symbolFar[0]) TextBuf_Printf(o, "  \"symbol_far\": \"%s\",\n", c->symbolFar);
    TextBuf_Printf(o, "  \"far\": \"0x%08lX\",\n  \"fsr\": \"0x%08lX\",\n  \"cpsr\": \"0x%08lX\",\n",
                   c->far, c->fsr, c->cpsr);
    TextBuf_Printf(o, "  \"summary\": \"");
    Json_Text(o, c->summary);
    TextBuf_Printf(o, "\",\n");
}

void ReportCrash_CodeStack(TextBuf *o, const CrashSnapshot *c)
{
    write_words(o, "code", c->regs[15] - (CODE_WORDS - 1) * 4, CODE_WORDS);
    write_words(o, "stack", c->regs[13] & ~3u, STACK_WORDS);
}

void ReportCrash_Regions(TextBuf *o, const CrashSnapshot *c, bool *first)
{
    char label[16];
    u32 i, deleg = 0, vt = 0;

    Json_MemRow(o, "sp", c->regs[13], first);
    Json_MemRow(o, "lr", c->regs[14], first);
    for (i = 0; i < 13; ++i) {
        if (!MemScan_Plausible(c->regs[i])) continue;
        snprintf(label, sizeof(label), "r%lu", i);
        Json_MemRow(o, label, c->regs[i], first);
        // The tap's two-hop chase: this -> *(this+0x10) -> its vtable, which is where a null
        // delegate slot shows up.
        if (!MemScan_Read32(c->regs[i] + 0x10, &deleg) || !MemScan_Plausible(deleg)) continue;
        snprintf(label, sizeof(label), "r%lu+0x10", i);
        Json_MemRow(o, label, deleg, first);
        if (!MemScan_Read32(deleg, &vt) || !MemScan_Plausible(vt)) continue;
        snprintf(label, sizeof(label), "r%lu.deleg.vt", i);
        Json_MemRow(o, label, vt, first);
    }
}
