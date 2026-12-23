# Each case runs environment.xsh compare over two small probes.
const NATIVE = """{"cpu.count":"4","kernel.release":"7.0.1","limit.Max open files":"1024:1024"}"""

type Outcome = {code: Int, text: Str}

proc compare(ctx: TestContext, chroot: Str, declared: Str) -> Result[Outcome, Error] {
  let scene = test.temp_dir(ctx, name: "compare")?
  fp"{scene}/native.json".write(NATIVE)
  fp"{scene}/chroot.json".write(chroot)
  fp"{scene}/declared.tsv".write(declared)
  let out = run.capture --text xsh bench/corpus/environment.xsh -- compare $scene/native.json $scene/chroot.json $scene/declared.tsv
  Ok({code: out.status.exit_code()?, text: out.stdout + out.stderr})
}

test test_declared_difference_passes_with_its_reason { |ctx|
  let chroot = NATIVE.replace("7.0.1", with: "7.0.2")
  let outcome = compare(ctx, chroot, "# comment\nkernel.release\tdifferent runner images\n")?
  assert outcome.code == 0, outcome.text
  assert "| kernel.release | 7.0.1 | 7.0.2 | different runner images |" in outcome.text
}

test test_undeclared_difference_fails { |ctx|
  let outcome = compare(ctx, NATIVE.replace("1024:1024", with: "1024:4096"), "")?
  assert outcome.code == 1, outcome.text
  assert "undeclared environment difference: limit.Max open files: native 1024:1024, emulated 1024:4096" in outcome.text
}

test test_fact_on_one_side_only_fails { |ctx|
  let outcome = compare(ctx, """{"kernel.release":"7.0.1","limit.Max open files":"1024:1024"}""", "")?
  assert outcome.code == 1, outcome.text
  assert "undeclared environment difference: cpu.count: native 4, emulated (absent)" in outcome.text
}

test test_declared_difference_that_disappeared_fails { |ctx|
  let outcome = compare(ctx, NATIVE, "kernel.release\tdifferent runner images\n")?
  assert outcome.code == 1, outcome.text
  assert "declared environment difference no longer differs: kernel.release" in outcome.text
}

test test_malformed_declaration_fails { |ctx|
  let outcome = compare(ctx, NATIVE, "kernel.release\n")?
  assert outcome.code != 0, outcome.text
  assert "malformed declared difference: kernel.release" in outcome.text
}
