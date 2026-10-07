if 'CONFIG_TCG' not in config_all_accel
  subdir_done()
endif

riscv_ss.add(files(
  'bitmanip_helper.c',
  'crypto_helper.c',
  'fpu_helper.c',
  'm128_helper.c',
  'op_helper.c',
  'translate.c',
  'vcrypto_helper.c',
  'vector_helper.c',
  'vector_internals.c',
  'xsf_helper.c',
  'zce_helper.c'))


riscv_system_ss.add(files(
  'debug.c',
  'pmp.c',
))


riscv_user_ss.add(files(
  'cpu_helper.c',
  'csr.c',
  'tcg-cpu.c',
))


riscv_common_system_ss.add(files(
  'cpu_helper.c',
  'csr.c',
  'mips_csr.c',
  'pmu.c',
  'tcg-cpu.c',
  'th_csr.c',
))
