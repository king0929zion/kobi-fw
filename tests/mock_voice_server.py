#!/usr/bin/env python3
"""Kobi r4 语音协议 mock 服务器（主机测试用）。

一个端口同时提供：
  * WebSocket  /api-ws/v1/inference                  —— DashScope Paraformer 实时识别 / CosyVoice 流式合成（run-task / continue-task / finish-task）
  * WebSocket  /api-ws/v1/realtime?model=...         —— Qwen-Omni-Realtime（session.update / input_audio_buffer.* / response.* / function call）
  * HTTP POST  /v1/chat/completions                   —— OpenAI 兼容流式（SSE，content 与 tool_calls 增量）
回放的事件 JSON 结构照抄阿里云百炼、DeepSeek 官方文档示例（见 docs/VOICE-r4.md 的链接），只替换文字与音频。
同时校验客户端请求是否符合文档（缺字段 / 未掩码 / 鉴权头缺失），违规写入 VIOLATION 行，测试读取后断言为 0。

按 Key 选择场景：sk-ok 正常；sk-bad 401；sk-asrfail 识别 task-failed；sk-ttsfail 合成 task-failed；
sk-silent 不回 task-started（超时）；sk-tool 对话先返回 tool_calls；sk-cut 流中途断开；sk-rtfail 实时 error 事件。
"""
import base64, socket, threading, json, base64, hashlib, struct, sys, math, time, os

LOG = sys.argv[2] if len(sys.argv) > 2 else '/tmp/kvmock.log'
lock = threading.Lock()
retry_once_seen = False
def log(msg):
    with lock:
        open(LOG, 'a').write(msg + '\n')
def violation(msg): log('VIOLATION ' + msg)

def pcm_tone(ms, rate=24000, f=440.0, amp=3000):
    n = rate * ms // 1000
    return b''.join(struct.pack('<h', int(amp * math.sin(2 * math.pi * f * i / rate))) for i in range(n))

# ---------------- WebSocket 帧 ----------------
def ws_send(c, op, data):
    if isinstance(data, str): data = data.encode()
    h = bytes([0x80 | op])
    n = len(data)
    if n < 126: h += bytes([n])
    elif n < 65536: h += bytes([126]) + struct.pack('>H', n)
    else: h += bytes([127]) + struct.pack('>Q', n)
    c.sendall(h + data)
def recv_exact(c, n, buf):
    while len(buf[0]) < n:
        d = c.recv(65536)
        if not d: raise ConnectionError
        buf[0] += d
    out, buf[0] = buf[0][:n], buf[0][n:]
    return out
def ws_recv(c, buf):
    """返回 (op, payload)；校验客户端掩码（RFC 6455 要求客户端帧必须掩码）"""
    msg, mop = b'', None
    while True:
        b0, b1 = recv_exact(c, 2, buf)
        fin, op, masked, n = b0 & 0x80, b0 & 0x0F, b1 & 0x80, b1 & 0x7F
        if n == 126: n = struct.unpack('>H', recv_exact(c, 2, buf))[0]
        elif n == 127: n = struct.unpack('>Q', recv_exact(c, 8, buf))[0]
        if not masked: violation('client frame not masked')
        mk = recv_exact(c, 4, buf) if masked else b'\0\0\0\0'
        p = bytearray(recv_exact(c, n, buf))
        for i in range(n): p[i] ^= mk[i & 3]
        if op == 9: ws_send(c, 10, bytes(p)); continue
        if op in (1, 2): mop = op
        msg += bytes(p)
        if op == 8: return 8, msg
        if fin: return mop, msg

def handshake_reply(c, key):
    acc = base64.b64encode(hashlib.sha1((key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode()).digest()).decode()
    c.sendall(('HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n' % acc).encode())

def need(obj, path, expect=None):
    cur = obj
    for k in path.split('.'):
        if not isinstance(cur, dict) or k not in cur: violation('missing ' + path); return None
        cur = cur[k]
    if expect is not None and cur != expect: violation('%s=%r expected %r' % (path, cur, expect))
    return cur

# ---------------- DashScope inference（ASR / TTS） ----------------
def dash_hdr(tid, ev, **kw):
    h = {'task_id': tid, 'event': ev, 'attributes': {}}; h.update(kw); return h

def handle_inference(c, buf, key):
    op, m = ws_recv(c, buf)
    if op != 1: violation('first message not text'); return
    j = json.loads(m)
    need(j, 'header.action', 'run-task'); need(j, 'header.streaming', 'duplex'); tid = need(j, 'header.task_id')
    need(j, 'payload.task_group', 'audio'); task = need(j, 'payload.task'); need(j, 'payload.model'); need(j, 'payload.input')
    log('run-task task=%s model=%s' % (task, j['payload'].get('model')))
    if key == 'sk-silent': time.sleep(10); return
    if task == 'asr':
        need(j, 'payload.function', 'recognition'); need(j, 'payload.parameters.format', 'pcm'); need(j, 'payload.parameters.sample_rate')
        if key == 'sk-asrfail':
            ws_send(c, 1, json.dumps({'header': dash_hdr(tid, 'task-failed', error_code='CLIENT_ERROR', error_message='request timeout after 23 seconds.'), 'payload': {}})); return
        ws_send(c, 1, json.dumps({'header': dash_hdr(tid, 'task-started'), 'payload': {}}))
        audio = 0; sent_partial = False
        while True:
            op, m = ws_recv(c, buf)
            if op == 2:
                audio += len(m)
                if audio > 48000 and not sent_partial:
                    sent_partial = True
                    ws_send(c, 1, json.dumps({'header': dash_hdr(tid, 'result-generated'), 'payload': {'output': {'sentence': {'begin_time': 170, 'end_time': None, 'text': '把音量', 'heartbeat': False, 'sentence_end': False, 'words': []}}, 'usage': None}}))
            elif op == 1:
                f = json.loads(m)
                need(f, 'header.action', 'finish-task'); need(f, 'header.streaming', 'duplex'); need(f, 'payload.input')
                if f['header'].get('task_id') != tid: violation('finish-task task_id mismatch')
                log('asr audio bytes=%d' % audio)
                text = '把音量调到三十。' if key == 'sk-tool' else '你好，我知道了'
                ws_send(c, 1, json.dumps({'header': dash_hdr(tid, 'result-generated'), 'payload': {'output': {'sentence': {'begin_time': 170, 'end_time': 920, 'text': text, 'heartbeat': False, 'sentence_end': True, 'words': []}}, 'usage': {'duration': 3}}}))
                ws_send(c, 1, json.dumps({'header': dash_hdr(tid, 'task-finished'), 'payload': {'output': {}, 'usage': None}}))
            elif op == 8: return
    elif task == 'tts':
        need(j, 'payload.function', 'SpeechSynthesizer'); need(j, 'payload.parameters.text_type', 'PlainText'); need(j, 'payload.parameters.voice')
        need(j, 'payload.parameters.format', 'pcm'); rate = need(j, 'payload.parameters.sample_rate') or 24000
        # r4.0 语速：parameters.rate（CosyVoice 0.5–2，默认 1）；越界或类型不对记违规
        sp = j.get('payload', {}).get('parameters', {}).get('rate', 1.0)
        if not isinstance(sp, (int, float)) or isinstance(sp, bool) or not (0.5 <= sp <= 2.0): violation('tts rate out of range: %r' % (sp,))
        log('tts rate=%.2f' % float(sp))
        ws_send(c, 1, json.dumps({'header': dash_hdr(tid, 'task-started', task_uuid='477a77e06a26427eb9745a4f1b1366dc'), 'payload': {}}))
        idx = 0; chars = 0
        while True:
            op, m = ws_recv(c, buf)
            if op == 8: return
            f = json.loads(m)
            act = need(f, 'header.action')
            if f['header'].get('task_id') != tid: violation('tts task_id mismatch')
            attrs = {'x-dashscope-inner-response-type': 'ws'}
            if act == 'continue-task':
                text = need(f, 'payload.input.text') or ''
                chars += len(text); log('tts text=%s' % text)
                if key == 'sk-ttsfail':
                    ws_send(c, 1, json.dumps({'header': {'task_id': tid, 'event': 'task-failed', 'error_code': 'InvalidParameter', 'error_message': 'Request format is invalid!'}, 'payload': {}})); return
                ws_send(c, 1, json.dumps({'header': {'task_id': tid, 'event': 'result-generated', 'attributes': attrs}, 'payload': {'output': {'sentence': {'index': idx, 'words': []}, 'type': 'sentence-begin', 'original_text': text, 'normalized_text': text}}}))
                pcm = pcm_tone(150 + 20 * len(text), rate)
                for k in range(0, len(pcm), 4800):
                    ws_send(c, 1, json.dumps({'header': {'task_id': tid, 'event': 'result-generated', 'attributes': attrs}, 'payload': {'output': {'sentence': {'index': idx, 'words': []}, 'type': 'sentence-synthesis'}}}))
                    ws_send(c, 2, pcm[k:k + 4800])
                ws_send(c, 1, json.dumps({'header': {'task_id': tid, 'event': 'result-generated', 'attributes': attrs}, 'payload': {'output': {'sentence': {'index': idx, 'words': []}, 'type': 'sentence-end', 'original_text': text}, 'usage': {'characters': chars}}}))
                idx += 1
            elif act == 'finish-task':
                d = f.get('payload', {}).get('input', {}).get('directive')
                log('tts finish directive=%s' % d)
                ws_send(c, 1, json.dumps({'header': {'task_id': tid, 'event': 'task-finished', 'attributes': attrs}, 'payload': {'output': {}, 'usage': {'characters': chars}}}))
            else: violation('unknown tts action ' + str(act))

# ---------------- Qwen-Omni-Realtime ----------------
def handle_realtime(c, buf, key, model):
    n = [0]
    def ev(t, **kw):
        n[0] += 1; d = {'event_id': 'event_mock_%d' % n[0], 'type': t}; d.update(kw); ws_send(c, 1, json.dumps(d))
    ev('session.created', session={'object': 'realtime.session', 'model': model, 'modalities': ['text', 'audio'], 'voice': 'Tina', 'input_audio_format': 'pcm', 'output_audio_format': 'pcm'})
    audio = 0; responses = 0; tool_done = False
    while True:
        op, m = ws_recv(c, buf)
        if op == 8: return
        j = json.loads(m); t = j.get('type')
        if t == 'session.update':
            s = need(j, 'session') or {}
            if 'turn_detection' not in s or s['turn_detection'] is not None: violation('expected manual mode turn_detection=null')
            need(j, 'session.audio.input.format.sample_rate'); need(j, 'session.input_audio_transcription.model', 'qwen3-asr-flash-realtime')
            tl = s.get('tools') or []
            if not tl or tl[0].get('type') != 'function' or 'function' not in tl[0]: violation('tools format')
            if key == 'sk-rtfail':
                ev('error', error={'type': 'invalid_request_error', 'code': 'invalid_value', 'message': "Invalid modalities: ['audio'].", 'param': 'session.modalities'}); continue
            ev('session.updated', session=s)
        elif t == 'input_audio_buffer.append':
            audio += len(base64.b64decode(need(j, 'audio') or ''))
        elif t == 'input_audio_buffer.commit':
            log('rt audio bytes=%d' % audio)
            ev('input_audio_buffer.committed', item_id='item_user1')
        elif t == 'input_audio_buffer.clear':
            audio = 0; ev('input_audio_buffer.cleared')
        elif t == 'response.create':
            responses += 1
            ev('response.created', response={'id': 'resp_%d' % responses, 'object': 'realtime.response', 'status': 'in_progress'})
            if key == 'sk-tool' and not tool_done:
                ev('conversation.item.input_audio_transcription.completed', item_id='item_user1', content_index=0, transcript='把屏幕调暗一点。')
                ev('response.output_item.added', response_id='resp_1', output_index=0, item={'id': 'item_fc', 'object': 'realtime.item', 'type': 'function_call', 'status': 'in_progress', 'name': 'set_brightness', 'call_id': 'call_2be200f4cafe419b9530dd'})
                ev('response.function_call_arguments.delta', response_id='resp_1', item_id='item_fc', output_index=0, call_id='call_2be200f4cafe419b9530dd', delta='{"level":')
                ev('response.function_call_arguments.done', response_id='resp_1', item_id='item_fc', output_index=0, name='set_brightness', call_id='call_2be200f4cafe419b9530dd', arguments=' {"level": 40}')
                ev('response.done', response={'id': 'resp_1', 'object': 'realtime.response', 'status': 'completed', 'output': []})
                continue
            ev('conversation.item.input_audio_transcription.completed', item_id='item_user1', content_index=0, transcript='喂，你好。')
            for part in ['[emo:', 'happy]你好呀！', '有什么我可以帮你的吗？']:
                ev('response.audio_transcript.delta', response_id='resp_%d' % responses, item_id='item_a', output_index=0, content_index=0, delta=part)
                ev('response.audio.delta', response_id='resp_%d' % responses, item_id='item_a', output_index=0, content_index=0, delta=base64.b64encode(pcm_tone(200)).decode())
            ev('response.audio.done', response_id='resp_%d' % responses, item_id='item_a', output_index=0, content_index=0)
            ev('response.audio_transcript.done', response_id='resp_%d' % responses, item_id='item_a', output_index=0, content_index=0, transcript='你好呀！有什么我可以帮你的吗？')
            ev('response.done', response={'id': 'resp_%d' % responses, 'object': 'realtime.response', 'status': 'completed', 'output': [{'type': 'message', 'role': 'assistant', 'content': [{'type': 'audio', 'transcript': '你好呀！有什么我可以帮你的吗？'}]}]})
        elif t == 'conversation.item.create':
            it = need(j, 'item') or {}
            need(j, 'item.type', 'function_call_output'); need(j, 'item.call_id', 'call_2be200f4cafe419b9530dd'); need(j, 'item.output')
            log('rt tool output=%s' % it.get('output')); tool_done = True
        elif t == 'response.cancel':
            log('rt cancel'); ev('response.done', response={'id': 'resp_%d' % responses, 'status': 'cancelled', 'output': []})
        else:
            violation('unexpected client event ' + str(t))

# ---------------- OpenAI 兼容 chat/completions（SSE） ----------------
def sse(c, obj): c.sendall(('data: ' + json.dumps(obj, ensure_ascii=False) + '\n\n').encode())
def chunk(cid, delta, finish=None):
    return {'id': cid, 'object': 'chat.completion.chunk', 'created': 1, 'model': 'mock', 'choices': [{'index': 0, 'delta': delta, 'finish_reason': finish}]}
def handle_chat(c, headers, body, key):
    try: j = json.loads(body)
    except Exception: violation('chat body not json'); return
    if j.get('stream') is not True: violation('stream!=true')
    if not j.get('model'): violation('model missing')
    msgs = j.get('messages') or []
    tools = j.get('tools') or []
    tc_round = sum(1 for m in msgs if m.get('role') == 'tool')
    if (not tools or tools[0].get('type') != 'function') and not (key == 'sk-tool-disabled' or (key.startswith('sk-tool-') and tc_round >= 3)): violation('tools missing')
    log('chat model=%s n_msgs=%d last_role=%s thinking=%s enable_thinking=%s' % (j.get('model'), len(msgs), msgs[-1].get('role') if msgs else None, j.get('thinking'), j.get('enable_thinking')))
    if key == 'sk-bad':
        b = json.dumps({'error': {'message': 'Authentication Fails', 'type': 'authentication_error'}}).encode()
        c.sendall(b'HTTP/1.1 401 Unauthorized\r\nContent-Type: application/json\r\nContent-Length: %d\r\n\r\n' % len(b) + b); return
    c.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\n\r\n')
    def send(obj):
        d = ('data: ' + json.dumps(obj, ensure_ascii=False) + '\n\n').encode()
        c.sendall(b'%x\r\n' % len(d) + d + b'\r\n')
    has_tool_result = any(m.get('role') == 'tool' for m in msgs)
    if key.startswith('sk-tool-'):
        if key == 'sk-tool-disabled':
            if tools: violation('disabled tools were advertised')
        if tc_round >= 3 and tools: violation('fourth round still advertised tools')
        tool = 'set_volume'
        args = {'level': 30 if key == 'sk-tool-repeat' else 30 + tc_round}
        if key == 'sk-tool-await': args = {'level': 11}
        if key == 'sk-tool-failure': args = {'level': 13}
        if key == 'sk-tool-broken-json': args = '[]'
        if key == 'sk-tool-id-collision': args = {'level': 30 + tc_round}
        done = (key == 'sk-tool-resume' and tc_round >= 3) or (key == 'sk-tool-post-cut' and tc_round > 0)
        if key == 'sk-tool-post-cut' and done: return
        if not done:
            if tc_round == 0: send(chunk('tc', {'content': '我先看看。'}))
            args_text = args if isinstance(args, str) else json.dumps(args)
            send(chunk('tc', {'tool_calls': [{'index': 0, 'id': 'c0' if key == 'sk-tool-id-collision' else 'c%d' % tc_round,
                'type': 'function', 'function': {'name': tool, 'arguments': args_text}}]}))
        else: send(chunk('tc', {'content': '工具结果都已收到了。'}))
        send(chunk('tc', {}, 'stop' if done else 'tool_calls'))
        d = b'data: [DONE]\n\n'; c.sendall(b'%x\r\n' % len(d) + d + b'\r\n0\r\n\r\n'); return
    if key == 'sk-tool' and not has_tool_result:
        # 与百炼 Function Calling 文档流式示例一致：首块带 id + name + 部分参数，后续块只有参数片段
        send(chunk('c1', {'role': 'assistant', 'content': None, 'tool_calls': [{'index': 0, 'id': 'call_8f08d2b0fc0c4d8fab7123', 'type': 'function', 'function': {'name': 'set_volume', 'arguments': '{"level":'}}]}))
        send(chunk('c1', {'tool_calls': [{'index': 0, 'id': '', 'type': 'function', 'function': {'arguments': ' 30}'}}]}))
        send(chunk('c1', {}, 'tool_calls'))
        d = b'data: [DONE]\n\n'; c.sendall(b'%x\r\n' % len(d) + d + b'\r\n0\r\n\r\n'); return
    if has_tool_result:
        tm = [m for m in msgs if m.get('role') == 'tool'][-1]
        if not tm.get('tool_call_id'): violation('tool message without tool_call_id')
        a = [m for m in msgs if m.get('role') == 'assistant' and m.get('tool_calls')]
        if not a: violation('assistant tool_calls missing before tool message')
        parts = ['[emo:happy]', '好的，', '音量调到 30 了。']
    else:
        parts = ['[emo:', 'happy]你好呀！', '我是 Kobi。', '今天想聊点什么？']
    for i, p in enumerate(parts):
        send(chunk('c2', {'content': p}))
        if key == 'sk-cut' and i == 1:
            time.sleep(0.05); c.close(); return
        time.sleep(0.01)
    send(chunk('c2', {}, 'stop'))
    d = b'data: [DONE]\n\n'; c.sendall(b'%x\r\n' % len(d) + d + b'\r\n0\r\n\r\n')

# ---------------- r4.2：HTTP 语音供应商（OpenAI 兼容 Whisper / TTS，火山极速识别 / 合成） ----------------
def http_json(c, code, obj, extra=b''):
    b = json.dumps(obj, ensure_ascii=False).encode()
    c.sendall(b'HTTP/1.1 %d X\r\nContent-Type: application/json\r\n' % code + extra + b'Content-Length: %d\r\n\r\n' % len(b) + b)
def handle_http_speech(c, path, hdr, body, key):
    if path == '/v1/tools/asr':
        if b'name="file"' not in body or b'RIFF' not in body or b'name="model"' in body: violation('deepseek asr fields')
        log('deepseek-asr'); http_json(c,200,{'text':'你好，我知道了','duration_ms':1000}); return
    if path == '/v1/tools/tts':
        j = json.loads(body)
        if j.get('voice_id')!='stella' or j.get('format')!='pcm' or not j.get('text'): violation('deepseek tts body')
        log('deepseek-tts')
        if key.startswith('mock-tts-http-'):
            http_json(c, int(key.rsplit('-', 1)[1]), {'error': {'message': 'SYNTHETIC_PRIVATE_RESPONSE'}}); return
        if key == 'mock-tts-silent-head':
            time.sleep(2); return
        if key in ('mock-probe-large-cl', 'mock-probe-large-chunk', 'mock-probe-large-cut', 'mock-tts-long-cut', 'mock-probe-stall', 'mock-probe-rst', 'mock-tts-retry'):
            head = b'HTTP/1.1 200 OK\r\nContent-Type:\tapplication/octet-stream\r\n'
            big = b'\x01\x02' * 37000  # 74,000 bytes (>64 KiB)
            if key == 'mock-probe-large-cl':
                c.sendall(head + b'Content-Length:\t74000 \t\r\n\r\n' + big); return
            if key in ('mock-probe-large-chunk', 'mock-probe-large-cut'):
                c.sendall(head + b'Transfer-Encoding:\tChunked \t\r\n\r\n')
                for i in range(0, len(big), 5111):
                    x = big[i:i + 5111]
                    c.sendall(b'%x\r\n' % len(x) + x + b'\r\n')
                if key == 'mock-probe-large-chunk':
                    for tiny in (b'0', b'\r', b'\nX-Test: 1\r\n', b'\r', b'\n'):
                        c.sendall(tiny); time.sleep(.003)
                return
            if key == 'mock-probe-rst':
                c.sendall(head + b'\r\n\x01\x02')
                time.sleep(.04)
                c.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
                return
            if key == 'mock-probe-stall':
                c.sendall(head + b'Content-Length: 4\r\n\r\n\x01')
                time.sleep(.28)  # client polls 200 ms at a time, must continue after first poll
                c.sendall(b'\x02\x03\x04'); return
            if key == 'mock-tts-long-cut':
                c.sendall(head + b'Content-Length: 90000\r\n\r\n' + big)
                return
            if key == 'mock-tts-retry':
                global retry_once_seen
                with lock:
                    already = retry_once_seen
                    retry_once_seen = True
                c.sendall(head + b'Content-Length: 4\r\n\r\n' + (b'\x01\x02\x03\x04' if already else b'\x01\x02'))
                return
        mock_bodies = {
            'mock-tts-empty': b'Content-Length: 0\r\n\r\n',
            'mock-tts-single': b'Content-Length: 1\r\n\r\n\x01',
            'mock-tts-odd': b'Content-Length: 3\r\n\r\n\x01\x02\x03',
            'mock-tts-short-body': b'Content-Length: 8\r\n\r\n\x01\x02',
            'mock-tts-cut-chunk': b'Transfer-Encoding: chunked\r\n\r\n4\r\n\x01\x02',
            'mock-tts-cut-trailer': b'Transfer-Encoding: chunked\r\n\r\n2\r\n\x01\x02\r\n0\r\n',
            'mock-tts-bad-chunk': b'Transfer-Encoding: chunked\r\n\r\n+2\r\n\x01\x02\r\n0\r\n\r\n',
            'mock-tts-extended': b'Transfer-Encoding: chunked\r\n\r\n1;ext=12345678901234567890123456\r\n\x01\r\n1\r\n\x02\r\n0\r\nX-Test: 1\r\n\r\n',
            'mock-tts-close': b'\r\n\x01\x02',
        }
        if key in mock_bodies:
            c.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n' + mock_bodies[key]); return
        if key == 'mock-tts-json200':
            http_json(c, 200, {'error': {'message': 'SYNTHETIC_PRIVATE_RESPONSE'}}); return
        if key == 'mock-tts-second-drop' and '今天' in j['text']:
            return
        body=json.dumps({'input':j['text'],'model':'test','response_format':'pcm'}).encode()
        path='/audio/speech'
    if path.endswith('/audio/transcriptions'):
        ct = hdr.get('content-type', '')
        if not ct.startswith('multipart/form-data; boundary='): violation('asr multipart content-type ' + ct)
        bd = ct.split('boundary=', 1)[1].encode()
        if b'name="model"' not in body or b'filename="rec.wav"' not in body or b'RIFF' not in body or not body.rstrip().endswith(b'--' + bd + b'--'): violation('asr multipart body')
        i = body.find(b'RIFF'); sr = struct.unpack('<I', body[i + 24:i + 28])[0] if i >= 0 else 0
        log('oa-asr model=%s bytes=%d rate=%d' % ('whisper-1' if b'whisper-1' in body else '?', len(body), sr))
        if key == 'sk-bad': http_json(c, 401, {'error': {'message': 'Incorrect API key'}}); return
        http_json(c, 200, {'text': '你好，我知道了'}); return
    if path.endswith('/audio/speech'):
        j = json.loads(body)
        if j.get('response_format') != 'pcm' or not j.get('input') or not j.get('model'): violation('oa-tts body %r' % j)
        log('oa-tts text=%s voice=%s speed=%s' % (j.get('input'), j.get('voice'), j.get('speed')))
        if key == 'sk-bad': http_json(c, 401, {'error': {'message': 'Incorrect API key'}}); return
        pcm = pcm_tone(300)
        c.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: audio/pcm\r\nTransfer-Encoding: chunked\r\n\r\n')
        i = 0; sizes = [1, 7, 333, 4096]
        while i < len(pcm):                       # 故意用奇数大小的块：检验客户端跨块拼样本
            n = sizes[(i // 7) % 4]; d = pcm[i:i + n]; i += n
            c.sendall(b'%x\r\n' % len(d) + d + b'\r\n')
        c.sendall(b'0\r\n\r\n'); return
    if '/api/v3/auc/bigmodel/recognize/flash' in path:
        app, acc = hdr.get('x-api-app-key', ''), hdr.get('x-api-access-key', '')
        if not app or not acc or hdr.get('x-api-resource-id') != 'volc.bigasr.auc_turbo' or not hdr.get('x-api-request-id'): violation('volc asr headers')
        j = json.loads(body); a = base64.b64decode(j['audio']['data'])
        if a[:4] != b'RIFF': violation('volc asr audio not wav')
        log('volc-asr app=%s bytes=%d' % (app, len(a)))
        if acc == 'vk-bad': http_json(c, 200, {}, b'X-Api-Status-Code: 45000010\r\n'); return
        http_json(c, 200, {'result': {'text': '你好，我知道了'}}, b'X-Api-Status-Code: 20000000\r\n'); return
    if path.endswith('/api/v1/tts'):
        auth = hdr.get('authorization', '')
        j = json.loads(body)
        if not auth.startswith('Bearer;') or j['app'].get('appid') == '' or j['audio'].get('encoding') != 'pcm' or j['audio'].get('rate') != 24000: violation('volc tts req')
        log('volc-tts text=%s voice=%s' % (j['request'].get('text'), j['audio'].get('voice_type')))
        if auth == 'Bearer;vk-bad': http_json(c, 200, {'code': 3001, 'message': 'invalid'}); return
        http_json(c, 200, {'code': 3000, 'message': 'Success', 'data': base64.b64encode(pcm_tone(300)).decode()}); return
    c.sendall(b'HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n')

# ---------------- 连接分发 ----------------
def client(c):
    buf = [b'']
    try:
        while b'\r\n\r\n' not in buf[0]:
            d = c.recv(65536)
            if not d: return
            buf[0] += d
        head, buf[0] = buf[0].split(b'\r\n\r\n', 1)
        lines = head.decode().split('\r\n')
        method, path, _ = lines[0].split(' ', 2)
        hdr = {}
        for l in lines[1:]:
            k, v = l.split(':', 1); hdr[k.strip().lower()] = v.strip()
        auth = hdr.get('authorization', '')
        key = auth[7:] if auth.startswith('Bearer ') else ''
        volc = '/api/v3/auc/' in path or path.endswith('/api/v1/tts')
        if not key and not volc: violation('missing Authorization: Bearer on ' + path)
        if method == 'GET' and hdr.get('upgrade', '').lower() == 'websocket':
            if hdr.get('sec-websocket-version') != '13': violation('ws version')
            if key == 'sk-bad':
                c.sendall(b'HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n'); return
            handshake_reply(c, hdr['sec-websocket-key'])
            if path.startswith('/api-ws/v1/inference'): handle_inference(c, buf, key)
            elif path.startswith('/api-ws/v1/realtime'):
                model = path.split('model=', 1)[1] if 'model=' in path else ''
                if not model: violation('realtime model query missing')
                handle_realtime(c, buf, key, model)
            else: violation('unknown ws path ' + path)
        elif method == 'POST' and (path.endswith('/audio/transcriptions') or path.endswith('/audio/speech') or path.startswith('/v1/tools/') or volc):
            n = int(hdr.get('content-length', '0'))
            while len(buf[0]) < n:
                d = c.recv(65536)
                if not d: break
                buf[0] += d
            handle_http_speech(c, path, hdr, buf[0][:n], key)
        elif method == 'POST' and path.endswith('/chat/completions'):
            n = int(hdr.get('content-length', '0'))
            while len(buf[0]) < n:
                d = c.recv(65536)
                if not d: break
                buf[0] += d
            handle_chat(c, hdr, buf[0][:n].decode(), key)
        else:
            c.sendall(b'HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n')
    except (ConnectionError, BrokenPipeError, ConnectionResetError, OSError):
        pass
    finally:
        try: c.close()
        except Exception: pass

def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 18765
    open(LOG, 'w').close()
    s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('127.0.0.1', port)); s.listen(16)
    print('READY', s.getsockname()[1], flush=True)
    while True:
        c, _ = s.accept()
        threading.Thread(target=client, args=(c,), daemon=True).start()

if __name__ == '__main__':
    main()
