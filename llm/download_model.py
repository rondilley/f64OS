#!/usr/bin/env python3
"""Download Karpathy's TinyStories 15M Llama2 model & tokenizer for f64OS,
and quantize stories15M.bin (fp32, ~60 MiB) into q8_0 format (~16.3 MiB).

Output files in ../disk_files/llm/:
  - tokenizer.bin  (Llama 2 32k BPE tokenizer, ~430 KiB)
  - stories15m.q8  (q8_0 quantized 15M TinyStories model, group_size=32)
"""
import os
import struct
import sys
import urllib.request

OUT_DIR = os.path.normpath(os.path.join(os.path.dirname(__file__), "..", "disk_files", "llm"))
TOK_URL = "https://raw.githubusercontent.com/karpathy/llama2.c/master/tokenizer.bin"
MODEL_URL = "https://huggingface.co/karpathy/tinyllamas/resolve/main/stories15M.bin"

MAGIC = 0x616B3432  # "ak42"
VERSION = 2
GROUP_SIZE = 32     # divides dim=288 (9*32) and hidden_dim=768 (24*32)


def download(url: str, dst: str) -> None:
    print(f"Downloading {url} -> {dst} ...")
    req = urllib.request.Request(url, headers={"User-Agent": "f64OS-llm-fetcher/1.0"})
    with urllib.request.urlopen(req) as resp, open(dst, "wb") as out:
        total = int(resp.headers.get("Content-Length", "0") or 0)
        done = 0
        while True:
            chunk = resp.read(1 << 20)
            if not chunk:
                break
            out.write(chunk)
            done += len(chunk)
            if total:
                pct = done * 100 // total
                print(f"\r  {done / (1 << 20):.1f} / {total / (1 << 20):.1f} MiB ({pct}%)", end="", flush=True)
    print()


def quantize_tensor(floats_bytes: bytes, n_elems: int, gs: int, out_f) -> None:
    """Quantize n_elems little-endian float32 values into Q8_0 (int8 q + float32 scales)."""
    try:
        import numpy as np
        arr = np.frombuffer(floats_bytes, dtype=np.float32, count=n_elems).reshape(-1, gs)
        wmax = np.max(np.abs(arr), axis=1)
        scale = wmax / 127.0
        inv = np.where(scale > 0, 1.0 / scale, 0.0)
        q = np.clip(np.round(arr * inv[:, None]), -127, 127).astype(np.int8)
        out_f.write(q.tobytes())
        out_f.write(scale.astype(np.float32).tobytes())
    except ImportError:
        vals = struct.unpack(f"<{n_elems}f", floats_bytes)
        q_buf = bytearray(n_elems)
        s_list = []
        for g in range(0, n_elems, gs):
            chunk = vals[g:g + gs]
            wmax = max(abs(x) for x in chunk)
            scale = wmax / 127.0
            s_list.append(scale)
            inv = (1.0 / scale) if scale > 0.0 else 0.0
            for i, v in enumerate(chunk):
                iv = int(round(v * inv))
                if iv < -127:
                    iv = -127
                elif iv > 127:
                    iv = 127
                q_buf[g + i] = iv & 0xFF
        out_f.write(q_buf)
        out_f.write(struct.pack(f"<{len(s_list)}f", *s_list))


def quantize_model(fp32_path: str, q8_path: str) -> None:
    print(f"Quantizing {fp32_path} -> {q8_path} (q8_0, group_size={GROUP_SIZE}) ...")
    with open(fp32_path, "rb") as fin:
        hdr = fin.read(28)
        dim, hidden_dim, n_layers, n_heads, n_kv_heads, vocab_size, seq_len = struct.unpack("<7i", hdr)
        shared_weights = 1 if vocab_size > 0 else 0
        vocab_size = abs(vocab_size)
        head_size = dim // n_heads
        kv_dim = (dim * n_kv_heads) // n_heads

        print(f"  Config: dim={dim}, hidden={hidden_dim}, layers={n_layers}, heads={n_heads}/{n_kv_heads}, vocab={vocab_size}, seq={seq_len}, shared={shared_weights}")
        assert dim % GROUP_SIZE == 0 and hidden_dim % GROUP_SIZE == 0 and kv_dim % GROUP_SIZE == 0

        def read_floats(n: int) -> bytes:
            b = fin.read(n * 4)
            assert len(b) == n * 4, f"Unexpected EOF reading {n} floats (got {len(b)} bytes)"
            return b

        # Read v0 fp32 layout
        tok_emb = read_floats(vocab_size * dim)
        rms_att = read_floats(n_layers * dim)
        wq = read_floats(n_layers * dim * (n_heads * head_size))
        wk = read_floats(n_layers * dim * kv_dim)
        wv = read_floats(n_layers * dim * kv_dim)
        wo = read_floats(n_layers * (n_heads * head_size) * dim)
        rms_ffn = read_floats(n_layers * dim)
        w1 = read_floats(n_layers * dim * hidden_dim)
        w2 = read_floats(n_layers * hidden_dim * dim)
        w3 = read_floats(n_layers * dim * hidden_dim)
        rms_final = read_floats(dim)
        # Skip legacy freq_cis_real / freq_cis_imag if present
        _freq_real = read_floats(seq_len * head_size // 2)
        _freq_imag = read_floats(seq_len * head_size // 2)
        wcls = None if shared_weights else read_floats(vocab_size * dim)

    with open(q8_path, "wb") as fout:
        # 256-byte v2 header
        h = struct.pack("<Ii7iBi", MAGIC, VERSION, dim, hidden_dim, n_layers, n_heads, n_kv_heads, vocab_size, seq_len, shared_weights, GROUP_SIZE)
        fout.write(h + b"\x00" * (256 - len(h)))

        # Unquantized RMSNorm weights (fp32)
        fout.write(rms_att)
        fout.write(rms_ffn)
        fout.write(rms_final)

        # Quantized weight matrices (Q8_0)
        quantize_tensor(tok_emb, vocab_size * dim, GROUP_SIZE, fout)
        quantize_tensor(wq, n_layers * dim * (n_heads * head_size), GROUP_SIZE, fout)
        quantize_tensor(wk, n_layers * dim * kv_dim, GROUP_SIZE, fout)
        quantize_tensor(wv, n_layers * dim * kv_dim, GROUP_SIZE, fout)
        quantize_tensor(wo, n_layers * (n_heads * head_size) * dim, GROUP_SIZE, fout)
        quantize_tensor(w1, n_layers * dim * hidden_dim, GROUP_SIZE, fout)
        quantize_tensor(w2, n_layers * hidden_dim * dim, GROUP_SIZE, fout)
        quantize_tensor(w3, n_layers * dim * hidden_dim, GROUP_SIZE, fout)
        if not shared_weights and wcls is not None:
            quantize_tensor(wcls, vocab_size * dim, GROUP_SIZE, fout)

    size_mb = os.path.getsize(q8_path) / (1 << 20)
    print(f"  Wrote {q8_path} ({size_mb:.2f} MiB)")


def main() -> int:
    os.makedirs(OUT_DIR, exist_ok=True)
    tok_path = os.path.join(OUT_DIR, "tokenizer.bin")
    q8_path = os.path.join(OUT_DIR, "stories15m.q8")
    tmp_fp32 = "/tmp/stories15M.bin"

    if not os.path.exists(tok_path):
        download(TOK_URL, tok_path)
    else:
        print(f"Already have {tok_path}")

    if not os.path.exists(q8_path):
        if not os.path.exists(tmp_fp32):
            download(MODEL_URL, tmp_fp32)
        quantize_model(tmp_fp32, q8_path)
        if os.path.exists(tmp_fp32):
            os.unlink(tmp_fp32)
    else:
        print(f"Already have {q8_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
