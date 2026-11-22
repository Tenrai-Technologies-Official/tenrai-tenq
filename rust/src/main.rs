use std::env;
use tenq::tenq::*;

fn fixture() -> [u8; 323] {
    let mut p = [0u8; 323];
    p[0..11].copy_from_slice(b"TRAI_POW_V1");
    for i in 0..48 {
        p[OFF_CHAIN + i] = (i as u8).wrapping_mul(3).wrapping_add(1);
    }
    p[59] = 0;
    p[60] = 1;
    p[OFF_ALGO] = ALGORITHM_ID;
    for i in 0..48 {
        p[OFF_WORKREF + i] = 0xa5u8 ^ (i as u8);
    }
    for (i, byte) in p.iter_mut().enumerate().take(OFF_NONCE).skip(110) {
        *byte = (i as u8).wrapping_mul(17).wrapping_add(23);
    }
    for i in 0..32 {
        p[OFF_NONCE + i] = i as u8;
    }
    for i in 0..32 {
        p[OFF_EXTRANONCE + i] = (i as u8).wrapping_mul(5);
    }
    p
}

fn main() {
    let args: Vec<String> = env::args().collect();
    let name = args.get(1).map(|s| s.as_str()).unwrap_or("test");
    let count: u64 = args.get(2).and_then(|s| s.parse().ok()).unwrap_or(256);
    let profile = match name {
        "bench" => PROFILE_BENCH,
        "prod2g" => PROFILE_PROD2G,
        _ => PROFILE_TEST,
    };

    let pre = fixture();
    let mut chain = [0u8; 48];
    chain.copy_from_slice(&pre[OFF_CHAIN..OFF_CHAIN + 48]);
    let es = epoch_seed(profile, &chain, 7).unwrap();
    let cache = make_cache(profile, &chain, 7).unwrap();
    let ds = make_dataset(profile, &cache, &es).unwrap();

    let mut d: u64 = 0xcbf2_9ce4_8422_2325;
    for i in 0..count {
        let mut p = pre;
        for j in 0..8 {
            p[OFF_NONCE + j] = (i >> (8 * j)) as u8;
        }
        let v = evaluate(profile, &p, &es, &ds).unwrap();
        for byte in v {
            d ^= byte as u64;
            d = d.wrapping_mul(0x100_0000_01b3);
        }
    }
    println!(
        "digest profile={} count={} revision={} value={:016x}",
        name, count, SPEC_REVISION, d
    );
}
