const FULL = ["suite/a.xsh::t1", "suite/a.xsh::t2", "suite/a.xsh::t3", "suite/a.xsh::t4"]

type Outcome = {code: Int, text: Str}
type Manifest = {shard: Int, shards: Int, stride: Int, tests: Int}

proc invoke(args: List[Str]) -> Result[Outcome, Error] {
  let argv = args
  let out = run.capture --text xsh bench/corpus/run.xsh -- @argv
  Ok({code: out.status.exit_code()?, text: out.stdout + out.stderr})
}

proc write_shard(dir: Path, shard: Int, ids: List[Str], lines: List[Str]) -> Result[Unit, Error] {
  dir.mkdir(parents: true)?
  fp"{dir}/xsh-ids.json".write(json.encode(ids)? + "\n")?
  let manifest = Manifest(shard: shard, shards: 2, stride: 10, tests: ids.len())
  fp"{dir}/xsh-shard.json".write(json.encode(manifest)? + "\n")?
  fp"{dir}/xsh.log".write(lines.join("\n") + "\n")?
  Ok(())
}

proc make_scene(ctx: TestContext) -> Result[Path, Error] {
  let scene = test.temp_dir(ctx, name: "shards")?
  let native = fp"{scene}/native"
  native.mkdir(parents: true)?
  fp"{native}/xsh-ids.json".write(json.encode(FULL)? + "\n")?
  write_shard(fp"{scene}/shards/chroot-xsh-0", 0, ["suite/a.xsh::t1", "suite/a.xsh::t3"], [
    "running 2 tests",
    "suite/a.xsh::t1 ... ok 1ms",
    "suite/a.xsh::t3 ... skipped: reason 2ms",
    "test result: ok. 1 passed; 0 failed; 1 skipped",
  ])?
  write_shard(fp"{scene}/shards/chroot-xsh-1", 1, ["suite/a.xsh::t2", "suite/a.xsh::t4"], [
    "running 2 tests",
    "suite/a.xsh::t2 ... FAILED 3ms",
    "suite/a.xsh::t4 ... ok 4ms",
    "test result: FAILED. 1 passed; 1 failed; 0 skipped",
  ])?
  Ok(scene)
}

proc merge_scene(scene: Path, out: Path) -> Result[Outcome, Error] {
  invoke([
    "merge",
    f"{scene}/native",
    f"{scene}/shards",
    f"{out}",
    "--shards", "2",
    "--stride", "10",
  ])
}

proc expect_refusal(scene: Path, out: Path, expected: Str) -> Result[Unit, Error] {
  let result = merge_scene(scene, out)?
  assert result.code != 0, f"merge unexpectedly succeeded: {result.text}"
  assert expected in result.text, f"missing '{expected}' in: {result.text}"
  let log_exists = (out / "xsh.log").exists()?
  assert ! log_exists, "merge wrote xsh.log after failing"
  Ok(())
}

test test_select_partition_is_disjoint_complete_and_deterministic { |ctx|
  let scene = test.temp_dir(ctx, name: "select")?
  var eligible: List[Str] = []
  for i in range(23) {
    eligible += [f"suite/t.xsh::test_{i}"]
  }
  let ids_file = fp"{scene}/eligible.json"
  ids_file.write(json.encode(eligible)? + "\n")?
  let stride = 3
  let shards = 4
  let base = fp"{scene}/unsharded"
  let base_result = invoke(["select", f"{ids_file}", f"{base}", "--stride", "3"])?
  assert base_result.code == 0, base_result.text
  let base_again = fp"{scene}/unsharded-again"
  let again_result = invoke(["select", f"{ids_file}", f"{base_again}", "--stride", "3", "--shards", "1", "--shard", "0"])?
  assert again_result.code == 0, again_result.text
  let base_text = fp"{base}/xsh-ids.json".read_text()?
  assert base_text == fp"{base_again}/xsh-ids.json".read_text()?
  let expected = collect {
    for i in range(eligible.len()) {
      yield eligible[i] when i % stride == 0
    }
  }
  let base_ids = json.decode(base_text)?.require(List[Str])?
  assert base_ids == expected
  var seen: Map[Bool] = {}
  var seen_count = 0
  for shard in range(shards) {
    let out = fp"{scene}/shard-{shard}"
    let result = invoke(["select", f"{ids_file}", f"{out}", "--stride", "3", "--shards", "4", "--shard", f"{shard}"])?
    assert result.code == 0, result.text
    let ids = json.decode(fp"{out}/xsh-ids.json".read_text()?)?.require(List[Str])?
    assert ! ids.is_empty()
    for id in ids {
      assert id in expected, id
      assert id not in seen, id
      seen[id] = true
      seen_count += 1
    }
    let out_again = fp"{scene}/shard-{shard}-again"
    let rerun = invoke(["select", f"{ids_file}", f"{out_again}", "--stride", "3", "--shards", "4", "--shard", f"{shard}"])?
    assert rerun.code == 0, rerun.text
    assert fp"{out}/xsh-ids.json".read_text()? == fp"{out_again}/xsh-ids.json".read_text()?
    assert fp"{out}/xsh-shard.json".read_text()? == fp"{out_again}/xsh-shard.json".read_text()?
  }
  assert seen_count == expected.len(), f"shards held {seen_count} tests, expected {expected.len()}"
}

test test_select_rejects_invalid_shard { |ctx|
  let scene = test.temp_dir(ctx, name: "select-invalid")?
  let ids_file = fp"{scene}/eligible.json"
  ids_file.write(json.encode(FULL)? + "\n")?
  let result = invoke(["select", f"{ids_file}", f"{scene}/bad", "--shards", "2", "--shard", "2"])?
  assert result.code != 0
  assert "out of range" in result.text, result.text
  let stride = invoke(["select", f"{ids_file}", f"{scene}/bad-stride", "--stride", "0"])?
  assert stride.code != 0
  assert "stride must be positive" in stride.text, stride.text
}

test test_merge_validates_and_combines_shards { |ctx|
  let scene = make_scene(ctx)?
  let out = fp"{scene}/out"
  let result = merge_scene(scene, out)?
  assert result.code == 0, result.text
  let merged_ids = fp"{out}/xsh-ids.json".read_text()?
  assert merged_ids == fp"{scene}/native/xsh-ids.json".read_text()?
  let lines = fp"{out}/xsh.log".read_lines()?
  assert lines[0] == "running 4 tests"
  assert lines[lines.len() - 1] == "test result: FAILED. 2 passed; 1 failed; 1 skipped"
  assert "suite/a.xsh::t3 ... skipped: reason 2ms" in lines
}

test test_merge_accepts_a_shard_with_skips_and_no_failure { |ctx|
  let scene = make_scene(ctx)?
  let log = fp"{scene}/shards/chroot-xsh-0/xsh.log"
  log.write(log.read_text()?.replace("test result: ok.", with: "test result: INCOMPLETE."))?
  let out = fp"{scene}/out"
  let result = merge_scene(scene, out)?
  assert result.code == 0, result.text
  let lines = fp"{out}/xsh.log".read_lines()?
  assert lines[lines.len() - 1] == "test result: FAILED. 2 passed; 1 failed; 1 skipped"
}

test test_merge_refuses_an_incomplete_shard_without_skips { |ctx|
  let scene = make_scene(ctx)?
  let log = fp"{scene}/shards/chroot-xsh-0/xsh.log"
  log.write("running 2 tests\nsuite/a.xsh::t1 ... ok 1ms\nsuite/a.xsh::t3 ... ok 2ms\ntest result: INCOMPLETE. 2 passed; 0 failed; 0 skipped\n")?
  expect_refusal(scene, fp"{scene}/out", "summary status INCOMPLETE disagrees with 0 failed and 0 skipped")?
}

test test_merge_refuses_missing_shard { |ctx|
  let scene = make_scene(ctx)?
  let shard = fp"{scene}/shards/chroot-xsh-1"
  shard.rename(to: fp"{scene}/moved-shard")?
  expect_refusal(scene, fp"{scene}/out", "missing shard result 1 of 2")?
}

test test_merge_refuses_missing_log { |ctx|
  let scene = make_scene(ctx)?
  let log = fp"{scene}/shards/chroot-xsh-0/xsh.log"
  log.rename(to: fp"{scene}/moved-log")?
  expect_refusal(scene, fp"{scene}/out", "has no xsh.log")?
}

test test_merge_refuses_truncated_log { |ctx|
  let scene = make_scene(ctx)?
  let log = fp"{scene}/shards/chroot-xsh-0/xsh.log"
  log.write("running 2 tests\nsuite/a.xsh::t1 ... ok 1ms\n")?
  expect_refusal(scene, fp"{scene}/out", "truncated or unparsable log")?
}

test test_merge_refuses_header_mismatch { |ctx|
  let scene = make_scene(ctx)?
  let log = fp"{scene}/shards/chroot-xsh-0/xsh.log"
  log.write(log.read_text()?.replace("running 2 tests", with: "running 3 tests"))?
  expect_refusal(scene, fp"{scene}/out", "header says 3 tests")?
}

test test_merge_refuses_summary_mismatch { |ctx|
  let scene = make_scene(ctx)?
  let log = fp"{scene}/shards/chroot-xsh-0/xsh.log"
  log.write(log.read_text()?.replace("ok. 1 passed; 0 failed; 1 skipped", with: "ok. 2 passed; 0 failed; 0 skipped"))?
  expect_refusal(scene, fp"{scene}/out", "summary says 2 passed, parsed 1")?
}

test test_merge_refuses_missing_result { |ctx|
  let scene = make_scene(ctx)?
  let log = fp"{scene}/shards/chroot-xsh-0/xsh.log"
  log.write("running 2 tests\nsuite/a.xsh::t1 ... ok 1ms\ntest result: ok. 1 passed; 0 failed; 1 skipped\n")?
  expect_refusal(scene, fp"{scene}/out", "missing result for suite/a.xsh::t3")?
}

test test_merge_refuses_duplicate_result { |ctx|
  let scene = make_scene(ctx)?
  let log = fp"{scene}/shards/chroot-xsh-0/xsh.log"
  log.write("running 2 tests\nsuite/a.xsh::t1 ... ok 1ms\nsuite/a.xsh::t1 ... ok 1ms\nsuite/a.xsh::t3 ... skipped: reason 2ms\ntest result: ok. 2 passed; 0 failed; 1 skipped\n")?
  expect_refusal(scene, fp"{scene}/out", "duplicate result for suite/a.xsh::t1")?
}

test test_merge_refuses_duplicate_shard { |ctx|
  let scene = make_scene(ctx)?
  let duplicate = fp"{scene}/shards/duplicate"
  duplicate.mkdir(parents: true)?
  fp"{duplicate}/xsh-shard.json".write(fp"{scene}/shards/chroot-xsh-0/xsh-shard.json".read_text()?)?
  expect_refusal(scene, fp"{scene}/out", "duplicate shard result for shard 0")?
}

test test_merge_refuses_selection_disagreement { |ctx|
  let scene = make_scene(ctx)?
  fp"{scene}/shards/chroot-xsh-0/xsh-ids.json".write(json.encode(["suite/a.xsh::t1", "suite/a.xsh::t4"])? + "\n")?
  expect_refusal(scene, fp"{scene}/out", "selection disagrees with the full selection")?
}

test test_merge_refuses_missing_manifest { |ctx|
  let scene = make_scene(ctx)?
  let manifest = fp"{scene}/shards/chroot-xsh-0/xsh-shard.json"
  manifest.rename(to: fp"{scene}/moved-manifest")?
  expect_refusal(scene, fp"{scene}/out", "has no xsh-shard.json")?
}

test test_merge_refuses_manifest_stride_mismatch { |ctx|
  let scene = make_scene(ctx)?
  let manifest = fp"{scene}/shards/chroot-xsh-0/xsh-shard.json"
  manifest.write(manifest.read_text()?.replace("\"stride\":10", with: "\"stride\":11"))?
  expect_refusal(scene, fp"{scene}/out", "has stride 11, expected 10")?
}
