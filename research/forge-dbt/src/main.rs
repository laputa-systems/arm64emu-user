mod check;
mod emu;
mod image;
mod lower;
mod measure;
mod ops;
mod plan;
mod profile;
mod region;
mod tier2;

use check::{Bench, Rng, Tally};
use emu::Emu;
use image::{Compiler, Tier};
use region::{MAX_BLOCKS, Program, Region};

/// Entries in one cache below which a block is no candidate for tier two.
const HOT: u64 = 1024;

type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;

fn tier(name: &str) -> Result<Tier> {
    Tier::ALL.into_iter().find(|t| format!("{t:?}").eq_ignore_ascii_case(name)).ok_or_else(|| format!("no tier {name}").into())
}

fn shape(name: &str) -> Result<usize> {
    match name {
        "blocks" => Ok(1),
        "traces" => Ok(MAX_BLOCKS),
        _ => Err("blocks or traces".into()),
    }
}

/// The regions headed by the hottest `n` blocks, with the guest instructions
/// those blocks ran.
fn regions(emu: &mut Emu, p: &Program, n: usize, max_blocks: usize) -> Vec<(Region, u64)> {
    (0..n.min(p.blocks.len()))
        .filter_map(|i| Some((p.region(emu, i, max_blocks)?, p.blocks[i].entries * p.blocks[i].key.words.len() as u64)))
        .collect()
}

/// Puts back the words of a region: another program may have used the address.
fn load(emu: &mut Emu, r: &Region) {
    for p in &r.parts {
        emu.put_code(p.ir.pc, &p.ir.words);
    }
}

fn check(dir: &str, n: usize, shape_name: &str, tier_name: &str, states: u64) -> Result<()> {
    let mut emu = Emu::new();
    let p = Program::new(&profile::read_dir(dir.as_ref(), HOT)?);
    let mut bench = Bench::new(&mut emu);
    let _ticker = check::Ticker::new(emu.interrupt());
    let mut compiler = Compiler::new();
    let mut rng = Rng(0x1234_5678_9abc_def1);
    let (mut forge, mut emitter) = (Tally::default(), Tally::default());
    let (mut bad, mut refused, mut n_regions) = (0, 0, 0);
    for (r, _) in regions(&mut emu, &p, n, shape(shape_name)?) {
        load(&mut emu, &r);
        let image = match compiler.compile(&r, &emu.at, tier(tier_name)?) {
            Ok((image, _)) => image,
            Err(e) => {
                refused += 1;
                println!("refused {:#x}: {e}", r.pc);
                continue;
            }
        };
        emu.flush();
        let code = image.install(&emu, r.pc);
        n_regions += 1;
        bench.aim(&r);
        for s in 0..states {
            if s % 8 == 0 {
                bench.randomize(&mut rng);
            } else {
                bench.registers(&mut rng);
            }
            if let Err(e) = bench.compare(&emu, r.pc, code, &mut forge) {
                bad += 1;
                println!("region {:#x} ({} parts, {} insns) state {s}: {e}", r.pc, r.parts.len(), r.insns());
                break;
            }
        }
        if shape_name == "blocks" && r.parts[0].stop.is_none() {
            emu.flush();
            let b = emu.translate(r.pc).0;
            for s in 0..states / 8 {
                if s % 8 == 0 {
                    bench.randomize(&mut rng);
                } else {
                    bench.registers(&mut rng);
                }
                if let Err(e) = bench.compare(&emu, r.pc, emu.code(b), &mut emitter) {
                    println!("existing emitter {:#x} state {s}: {e}", r.pc);
                    break;
                }
            }
        }
    }
    println!("regions {n_regions}, refused {refused}, differing {bad}");
    println!("forge {forge:?}\nexisting emitter {emitter:?}");
    if bad > 0 { Err("differences".into()) } else { Ok(()) }
}

fn show(dir: &str, i: usize, shape_name: &str, tier_name: &str, out: &str) -> Result<()> {
    let mut emu = Emu::new();
    let p = Program::new(&profile::read_dir(dir.as_ref(), HOT)?);
    let r = p.region(&mut emu, i, shape(shape_name)?).ok_or("not in the subset")?;
    for part in &r.parts {
        println!("{:#x} {:?} stop {:?} taken0 {:.2}", part.ir.pc, part.next, part.stop, part.taken0);
        for (o, k) in part.ir.ops.iter().zip(&part.ir.insn_of) {
            println!("  {k:>3} {:?} w{} d{} a{} b{} cc{} imm {:#x} aux {:#x}", o.op(), o.w, o.dst, o.a, o.b, o.cc, o.imm, o.aux);
        }
    }
    let mut c = Compiler::new();
    println!("{}", c.print(&r, &emu.at, tier(tier_name)?)?);
    let (image, time) = c.compile(&r, &emu.at, tier(tier_name)?)?;
    println!("{} insns, {} bytes from Forge, {} in all, {time:?}", r.insns(), image.forge_bytes, image.code.len());
    std::fs::write(out, &image.code)?;
    Ok(())
}

/// Compiles the regions of the `n` hottest blocks into a file for the emulator.
fn build(emu: &mut Emu, p: &Program, n: usize, shape_name: &str, tier_name: &str, out: &str) -> Result<()> {
    let mut c = Compiler::new();
    let mut done = Vec::new();
    let mut refused = 0;
    let counters = measure::Counters::new();
    let before = counters.read();
    for i in 0..n.min(p.blocks.len()) {
        let Some(mut r) = p.region(emu, i, shape(shape_name)?) else { continue };
        let Ok((image, _)) = c.compile(&r, &emu.at, tier(tier_name)?) else {
            refused += 1;
            continue;
        };
        for part in &mut r.parts {
            part.ir.ops = Vec::new();
        }
        done.push((r, image));
    }
    let compile = counters.read()[1] - before[1];
    tier2::write(out, &done)?;
    let sum = |f: &dyn Fn(&(Region, image::Image)) -> usize| done.iter().map(f).sum::<usize>();
    println!(
        "{out}: {} regions, {refused} refused, {} parts, {} insns, {} bytes from Forge, {} in all; {:.1} G user cycles to form and compile them",
        done.len(), sum(&|d| d.0.parts.len()), sum(&|d| d.0.insns()), sum(&|d| d.1.forge_bytes as usize), sum(&|d| d.1.code.len()), compile as f64 / 1e9
    );
    Ok(())
}

/// Compile time and code size of the same regions at every tier, next to the
/// existing emitter's for the blocks they are made of.
fn cost(dir: &str, n: usize, shape_name: &str) -> Result<()> {
    let mut emu = Emu::new();
    let p = Program::new(&profile::read_dir(dir.as_ref(), HOT)?);
    let all = regions(&mut emu, &p, n, shape(shape_name)?);
    let insns: usize = all.iter().map(|(r, _)| r.insns()).sum();
    println!("{} regions, {insns} insns", all.len());
    let (mut ns, mut bytes, mut parts) = (0, 0, 0);
    for (r, _) in &all {
        load(&mut emu, r);
        emu.flush();
        for part in &r.parts {
            let t = std::time::Instant::now();
            let (_, len) = emu.translate(part.ir.pc);
            ns += t.elapsed().as_nanos() as u64;
            bytes += len as u64;
            parts += 1;
        }
    }
    println!("existing emitter: {} blocks, {:.2} us each, {:.0} bytes each, {:.1} bytes per insn", parts, ns as f64 / 1e3 / parts as f64, bytes as f64 / parts as f64, bytes as f64 / insns as f64);
    for t in Tier::ALL {
        let mut c = Compiler::new();
        let (mut sum, mut totals, mut forge, mut size) = (image::Timing::default(), Vec::new(), 0, 0);
        for (r, _) in &all {
            let (image, time) = c.compile(r, &emu.at, t)?;
            sum.lower += time.lower;
            sum.optimize += time.optimize;
            sum.codegen += time.codegen;
            sum.link += time.link;
            totals.push(time.total());
            forge += image.forge_bytes as u64;
            size += image.code.len() as u64;
        }
        totals.sort();
        let k = all.len() as f64;
        let us = |x: u64| x as f64 / 1e3 / k;
        println!(
            "{t:?}: {:.1} us per region (lower {:.1}, optimize {:.1}, codegen {:.1}, link {:.1}), median {:.1}, p99 {:.1}; {:.2} us per insn; bytes per insn {:.1} from Forge, {:.1} in all",
            us(sum.total()), us(sum.lower), us(sum.optimize), us(sum.codegen), us(sum.link),
            totals[totals.len() / 2] as f64 / 1e3, totals[totals.len() * 99 / 100] as f64 / 1e3,
            sum.total() as f64 / 1e3 / insns as f64, forge as f64 / insns as f64, size as f64 / insns as f64
        );
    }
    Ok(())
}

fn main() -> Result<()> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    match args.iter().map(String::as_str).collect::<Vec<_>>()[..] {
        ["profile", dir] => profile::report(&profile::read_dir(dir.as_ref(), 0)?),
        ["ops", dir] => ops::report(&mut Emu::new(), &profile::merge(&profile::read_dir(dir.as_ref(), 0)?)),
        ["check", dir, n, shape, tier, states] => check(dir, n.parse()?, shape, tier, states.parse()?)?,
        ["show", dir, i, shape, tier, out] => show(dir, i.parse()?, shape, tier, out)?,
        ["build", dir, ref rest @ ..] if rest.len() % 4 == 0 => {
            let mut emu = Emu::new();
            let p = Program::new(&profile::read_dir(dir.as_ref(), HOT)?);
            for c in rest.chunks(4) {
                build(&mut emu, &p, c[0].parse()?, c[1], c[2], c[3])?;
            }
        }
        ["measure", dir, n] => {
            let mut emu = Emu::new();
            let p = Program::new(&profile::read_dir(dir.as_ref(), HOT)?);
            measure::blocks(&mut emu, &p, n.parse()?)?;
        }
        ["plan", dir] => {
            let caches = profile::read_dir(dir.as_ref(), HOT)?;
            plan::report(&mut Emu::new(), &Program::new(&caches), &caches);
        }
        ["cost", dir, n, shape] => cost(dir, n.parse()?, shape)?,
        _ => return Err("usage: forge-dbt profile|ops DIR | check DIR N blocks|traces TIER STATES | show DIR I blocks|traces TIER OUT | build DIR [N blocks|traces TIER OUT]... | cost DIR N blocks|traces | measure DIR N | plan DIR".into()),
    }
    Ok(())
}
