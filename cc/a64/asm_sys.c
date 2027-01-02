// 内蔵アセンブラ: システムレジスタ、SYS 命令、バリア

#include "../asm_int.h"

//
// システム命令
//
typedef struct {
  const char *name;
  uint32_t enc; // op0:op1:CRn:CRm:op2 を MRS/MSR のビット位置（20:5）に置いたもの
} SysReg;

#define SR(op0, op1, crn, crm, op2) \
  ((((op0) & 3) << 19) | ((op1) << 16) | ((crn) << 12) | ((crm) << 8) | ((op2) << 5))

static const SysReg sysregs[] = {
  {"tpidr_el0", SR(3, 3, 13, 0, 2)},    {"tpidrro_el0", SR(3, 3, 13, 0, 3)},
  {"tpidr_el1", SR(3, 0, 13, 0, 4)},    {"nzcv", SR(3, 3, 4, 2, 0)},
  {"daif", SR(3, 3, 4, 2, 1)},          {"fpcr", SR(3, 3, 4, 4, 0)},
  {"fpsr", SR(3, 3, 4, 4, 1)},          {"currentel", SR(3, 0, 4, 2, 2)},
  {"spsel", SR(3, 0, 4, 2, 0)},         {"cntfrq_el0", SR(3, 3, 14, 0, 0)},
  {"cntpct_el0", SR(3, 3, 14, 0, 1)},   {"cntvct_el0", SR(3, 3, 14, 0, 2)},
  {"pmcr_el0", SR(3, 3, 9, 12, 0)},     {"pmcntenset_el0", SR(3, 3, 9, 12, 1)},
  {"pmccntr_el0", SR(3, 3, 9, 13, 0)},
  // PMU（ARM DDI 0487 D13.4。PMEVCNTR<n>・PMEVTYPER<n> は CRm = 0b10:n[4:3]・0b11:n[4:3]、op2 = n[2:0]）
  {"pmcntenclr_el0", SR(3, 3, 9, 12, 2)},  {"pmovsclr_el0", SR(3, 3, 9, 12, 3)},
  {"pmswinc_el0", SR(3, 3, 9, 12, 4)},  {"pmselr_el0", SR(3, 3, 9, 12, 5)},
  {"pmceid0_el0", SR(3, 3, 9, 12, 6)},  {"pmceid1_el0", SR(3, 3, 9, 12, 7)},
  {"pmxevtyper_el0", SR(3, 3, 9, 13, 1)},  {"pmxevcntr_el0", SR(3, 3, 9, 13, 2)},
  {"pmuserenr_el0", SR(3, 3, 9, 14, 0)},  {"pmovsset_el0", SR(3, 3, 9, 14, 3)},
  {"pmintenset_el1", SR(3, 0, 9, 14, 1)},  {"pmintenclr_el1", SR(3, 0, 9, 14, 2)},
  {"pmccfiltr_el0", SR(3, 3, 14, 15, 7)},  {"mdcr_el2", SR(3, 4, 1, 1, 1)},
  {"pmevcntr0_el0", SR(3, 3, 14, 8, 0)},  {"pmevtyper0_el0", SR(3, 3, 14, 12, 0)},
  {"pmevcntr1_el0", SR(3, 3, 14, 8, 1)},  {"pmevtyper1_el0", SR(3, 3, 14, 12, 1)},
  {"pmevcntr2_el0", SR(3, 3, 14, 8, 2)},  {"pmevtyper2_el0", SR(3, 3, 14, 12, 2)},
  {"pmevcntr3_el0", SR(3, 3, 14, 8, 3)},  {"pmevtyper3_el0", SR(3, 3, 14, 12, 3)},
  {"pmevcntr4_el0", SR(3, 3, 14, 8, 4)},  {"pmevtyper4_el0", SR(3, 3, 14, 12, 4)},
  {"pmevcntr5_el0", SR(3, 3, 14, 8, 5)},  {"pmevtyper5_el0", SR(3, 3, 14, 12, 5)},
  {"pmevcntr6_el0", SR(3, 3, 14, 8, 6)},  {"pmevtyper6_el0", SR(3, 3, 14, 12, 6)},
  {"pmevcntr7_el0", SR(3, 3, 14, 8, 7)},  {"pmevtyper7_el0", SR(3, 3, 14, 12, 7)},
  {"pmevcntr8_el0", SR(3, 3, 14, 9, 0)},  {"pmevtyper8_el0", SR(3, 3, 14, 13, 0)},
  {"pmevcntr9_el0", SR(3, 3, 14, 9, 1)},  {"pmevtyper9_el0", SR(3, 3, 14, 13, 1)},
  {"pmevcntr10_el0", SR(3, 3, 14, 9, 2)},  {"pmevtyper10_el0", SR(3, 3, 14, 13, 2)},
  {"pmevcntr11_el0", SR(3, 3, 14, 9, 3)},  {"pmevtyper11_el0", SR(3, 3, 14, 13, 3)},
  {"pmevcntr12_el0", SR(3, 3, 14, 9, 4)},  {"pmevtyper12_el0", SR(3, 3, 14, 13, 4)},
  {"pmevcntr13_el0", SR(3, 3, 14, 9, 5)},  {"pmevtyper13_el0", SR(3, 3, 14, 13, 5)},
  {"pmevcntr14_el0", SR(3, 3, 14, 9, 6)},  {"pmevtyper14_el0", SR(3, 3, 14, 13, 6)},
  {"pmevcntr15_el0", SR(3, 3, 14, 9, 7)},  {"pmevtyper15_el0", SR(3, 3, 14, 13, 7)},
  {"pmevcntr16_el0", SR(3, 3, 14, 10, 0)},  {"pmevtyper16_el0", SR(3, 3, 14, 14, 0)},
  {"pmevcntr17_el0", SR(3, 3, 14, 10, 1)},  {"pmevtyper17_el0", SR(3, 3, 14, 14, 1)},
  {"pmevcntr18_el0", SR(3, 3, 14, 10, 2)},  {"pmevtyper18_el0", SR(3, 3, 14, 14, 2)},
  {"pmevcntr19_el0", SR(3, 3, 14, 10, 3)},  {"pmevtyper19_el0", SR(3, 3, 14, 14, 3)},
  {"pmevcntr20_el0", SR(3, 3, 14, 10, 4)},  {"pmevtyper20_el0", SR(3, 3, 14, 14, 4)},
  {"pmevcntr21_el0", SR(3, 3, 14, 10, 5)},  {"pmevtyper21_el0", SR(3, 3, 14, 14, 5)},
  {"pmevcntr22_el0", SR(3, 3, 14, 10, 6)},  {"pmevtyper22_el0", SR(3, 3, 14, 14, 6)},
  {"pmevcntr23_el0", SR(3, 3, 14, 10, 7)},  {"pmevtyper23_el0", SR(3, 3, 14, 14, 7)},
  {"pmevcntr24_el0", SR(3, 3, 14, 11, 0)},  {"pmevtyper24_el0", SR(3, 3, 14, 15, 0)},
  {"pmevcntr25_el0", SR(3, 3, 14, 11, 1)},  {"pmevtyper25_el0", SR(3, 3, 14, 15, 1)},
  {"pmevcntr26_el0", SR(3, 3, 14, 11, 2)},  {"pmevtyper26_el0", SR(3, 3, 14, 15, 2)},
  {"pmevcntr27_el0", SR(3, 3, 14, 11, 3)},  {"pmevtyper27_el0", SR(3, 3, 14, 15, 3)},
  {"pmevcntr28_el0", SR(3, 3, 14, 11, 4)},  {"pmevtyper28_el0", SR(3, 3, 14, 15, 4)},
  {"pmevcntr29_el0", SR(3, 3, 14, 11, 5)},  {"pmevtyper29_el0", SR(3, 3, 14, 15, 5)},
  {"pmevcntr30_el0", SR(3, 3, 14, 11, 6)},  {"pmevtyper30_el0", SR(3, 3, 14, 15, 6)},
  {"cntp_tval_el0", SR(3, 3, 14, 2, 0)}, {"cntp_ctl_el0", SR(3, 3, 14, 2, 1)},
  {"cntp_cval_el0", SR(3, 3, 14, 2, 2)}, {"cntv_tval_el0", SR(3, 3, 14, 3, 0)},
  {"cntv_ctl_el0", SR(3, 3, 14, 3, 1)}, {"cntv_cval_el0", SR(3, 3, 14, 3, 2)},
  {"cnthctl_el2", SR(3, 4, 14, 1, 0)},  {"cntvoff_el2", SR(3, 4, 14, 0, 3)},
  {"midr_el1", SR(3, 0, 0, 0, 0)},      {"mpidr_el1", SR(3, 0, 0, 0, 5)},
  {"ctr_el0", SR(3, 3, 0, 0, 1)},       {"dczid_el0", SR(3, 3, 0, 0, 7)},
  {"id_aa64isar0_el1", SR(3, 0, 0, 6, 0)}, {"id_aa64mmfr0_el1", SR(3, 0, 0, 7, 0)},
  {"id_aa64pfr0_el1", SR(3, 0, 0, 4, 0)}, {"id_aa64pfr1_el1", SR(3, 0, 0, 4, 1)},
  {"sctlr_el1", SR(3, 0, 1, 0, 0)},     {"sctlr_el2", SR(3, 4, 1, 0, 0)},
  {"cpacr_el1", SR(3, 0, 1, 0, 2)},     {"cptr_el2", SR(3, 4, 1, 1, 2)},
  {"hcr_el2", SR(3, 4, 1, 1, 0)},       {"hstr_el2", SR(3, 4, 1, 1, 3)},
  {"scr_el3", SR(3, 6, 1, 1, 0)},
  {"ttbr0_el1", SR(3, 0, 2, 0, 0)},     {"ttbr1_el1", SR(3, 0, 2, 0, 1)},
  {"tcr_el1", SR(3, 0, 2, 0, 2)},       {"mair_el1", SR(3, 0, 10, 2, 0)},
  {"vbar_el1", SR(3, 0, 12, 0, 0)},     {"esr_el1", SR(3, 0, 5, 2, 0)},
  {"par_el1", SR(3, 0, 7, 4, 0)},       {"far_el1", SR(3, 0, 6, 0, 0)},       {"elr_el1", SR(3, 0, 4, 0, 1)},
  {"spsr_el1", SR(3, 0, 4, 0, 0)},      {"sp_el0", SR(3, 0, 4, 1, 0)},
  {"elr_el2", SR(3, 4, 4, 0, 1)},       {"spsr_el2", SR(3, 4, 4, 0, 0)},
  {"elr_el3", SR(3, 6, 4, 0, 1)},       {"spsr_el3", SR(3, 6, 4, 0, 0)},
  {"vpidr_el2", SR(3, 4, 0, 0, 0)},     {"vmpidr_el2", SR(3, 4, 0, 0, 5)},
};
static const SysOp sysops[] = {
  {"ic", "ialluis", 0, 7, 1, 0, false}, {"ic", "iallu", 0, 7, 5, 0, false},
  {"ic", "ivau", 3, 7, 5, 1, true},
  {"dc", "ivac", 0, 7, 6, 1, true},     {"dc", "isw", 0, 7, 6, 2, true},
  {"dc", "csw", 0, 7, 10, 2, true},     {"dc", "cisw", 0, 7, 14, 2, true},
  {"dc", "zva", 3, 7, 4, 1, true},      {"dc", "cvac", 3, 7, 10, 1, true},
  {"dc", "cvau", 3, 7, 11, 1, true},    {"dc", "civac", 3, 7, 14, 1, true},
  {"at", "s1e1r", 0, 7, 8, 0, true},    {"at", "s1e1w", 0, 7, 8, 1, true},
  {"at", "s1e0r", 0, 7, 8, 2, true},    {"at", "s1e0w", 0, 7, 8, 3, true},
  {"tlbi", "vmalle1is", 0, 8, 3, 0, false}, {"tlbi", "vae1is", 0, 8, 3, 1, true},
  {"tlbi", "aside1is", 0, 8, 3, 2, true},   {"tlbi", "vaae1is", 0, 8, 3, 3, true},
  {"tlbi", "vale1is", 0, 8, 3, 5, true},    {"tlbi", "vaale1is", 0, 8, 3, 7, true},
  {"tlbi", "vmalle1", 0, 8, 7, 0, false},   {"tlbi", "vae1", 0, 8, 7, 1, true},
  {"tlbi", "aside1", 0, 8, 7, 2, true},     {"tlbi", "vaae1", 0, 8, 7, 3, true},
  {"tlbi", "vale1", 0, 8, 7, 5, true},      {"tlbi", "vaale1", 0, 8, 7, 7, true},
  {"tlbi", "alle2", 4, 8, 7, 0, false},     {"tlbi", "alle1", 4, 8, 7, 4, false},
  {"tlbi", "alle2is", 4, 8, 3, 0, false},   {"tlbi", "alle1is", 4, 8, 3, 4, false},
};

const SysOp *find_sysop(const char *insn, const char *name) {
  name = skip_space(name);
  for (size_t i = 0; i < sizeof(sysops) / sizeof(*sysops); i++)
    if (!strcmp(sysops[i].insn, insn) && !strcasecmp(sysops[i].name, name))
      return &sysops[i];
  return NULL;
}

uint32_t parse_sysreg(const char *s) {
  s = skip_space(s);
  for (size_t i = 0; i < sizeof(sysregs) / sizeof(*sysregs); i++)
    if (!strcasecmp(s, sysregs[i].name))
      return sysregs[i].enc;
  // s3_3_c13_c0_2 の形
  int op0, op1, crn, crm, op2;
  if (sscanf(s, "%*[sS]%d_%d_%*[cC]%d_%*[cC]%d_%d", &op0, &op1, &crn, &crm, &op2) == 5)
    return SR(op0, op1, crn, crm, op2);
  asm_error("unknown system register '%s'", s);
}

int parse_barrier(const char *s) {
  static const char *const names[] = {"",    "oshld", "oshst", "osh", "", "nshld", "nshst", "nsh",
                                      "",    "ishld", "ishst", "ish", "", "ld",    "st",    "sy"};
  s = skip_space(s);
  if (!*s)
    return 15;
  for (int i = 0; i < 16; i++)
    if (names[i][0] && !strcasecmp(s, names[i]))
      return i;
  return parse_imm(s);
}
