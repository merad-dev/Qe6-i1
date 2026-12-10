import sys, os, numpy as np
sys.path.insert(0,os.path.join(os.environ.get('LLAMA_DIR','third_party/llama.cpp'),'gguf-py'))
import gguf
from gguf import GGUFReader, GGUFWriter, GGUFValueType
r=GGUFReader(os.path.join(os.environ.get('LLAMA_DIR','third_party/llama.cpp'),'models','ggml-vocab-qwen2.gguf'))
w=GGUFWriter('tiny.gguf','qwen2')
D=64;H=4;KV=2;L=2;FF=128;HD=D//H
toks=None
for k,f in r.fields.items():
    if k.startswith('GGUF.') or k=='general.architecture': continue
    if k.startswith('tokenizer.'):
        t=f.types[0]
        if t==GGUFValueType.ARRAY:
            it=f.types[-1]
            vals=[bytes(f.parts[i]).decode('utf8') if it==GGUFValueType.STRING else f.parts[i][0].item() for i in f.data]
            if k=='tokenizer.ggml.tokens': toks=len(vals)
            w.add_array(k,vals)
        elif t==GGUFValueType.STRING: w.add_string(k,bytes(f.parts[f.data[0]]).decode('utf8'))
        elif t==GGUFValueType.BOOL: w.add_bool(k,bool(f.parts[f.data[0]][0]))
        else:
            v=f.parts[f.data[0]][0].item()
            (w.add_uint32 if t in (GGUFValueType.UINT32,) else w.add_int32 if t==GGUFValueType.INT32 else w.add_uint32)(k,v)
print('vocab',toks)
w.add_context_length(2048); w.add_embedding_length(D); w.add_block_count(L); w.add_feed_forward_length(FF)
w.add_head_count(H); w.add_head_count_kv(KV); w.add_layer_norm_rms_eps(1e-6); w.add_rope_freq_base(10000.0); w.add_file_type(0)
rng=np.random.default_rng(1)
def T(name,*shape,scale=0.05): w.add_tensor(name,(rng.standard_normal(shape)*scale).astype(np.float32))
def O(name,n): w.add_tensor(name,np.ones(n,dtype=np.float32))
T('token_embd.weight',toks,D)
O('output_norm.weight',D)
for i in range(L):
    b=f'blk.{i}.'
    O(b+'attn_norm.weight',D); O(b+'ffn_norm.weight',D)
    T(b+'attn_q.weight',D,D); T(b+'attn_k.weight',KV*HD,D); T(b+'attn_v.weight',KV*HD,D); T(b+'attn_output.weight',D,D)
    T(b+'attn_q.bias',D,scale=0.0); T(b+'attn_k.bias',KV*HD,scale=0.0); T(b+'attn_v.bias',KV*HD,scale=0.0)
    T(b+'ffn_gate.weight',FF,D); T(b+'ffn_up.weight',FF,D); T(b+'ffn_down.weight',D,FF)
w.write_header_to_file(); w.write_kv_data_to_file(); w.write_tensors_to_file(); w.close()
