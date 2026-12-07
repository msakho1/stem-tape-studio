import { describe, expect, it, vi } from "vitest";
import { AckParser, FU_CLOSE, FU_QUERY, buildAck, dataFrame, streamHeader, streamSectors, VerifiedRate, uploadReport } from "../stream";
import { OP, LSTATUS, buildRequest, buildReply, encodeStreamOpen, parseStreamOpen, parseReply, parseXStats, encodeXStats, XSTATS_KEYS, hex, fromHex, parseInfo, encodeInfo, g32 } from "../frame";
import { LibraryClient, LinkError } from "../client";
import { uploadSong, useFastUpload, type PreparedImage } from "../flows";
import { MockLibraryDevice, planarStemChecksums } from "../mockDevice";
import { CAP_FLAG } from "../../stemTapeFormat";
import { crc32 } from "../../crc32";
import { songChecksumFromStems } from "../../pcm16";
import { Sp1Transport, Sp1Session, type SerialLikePort } from "../../protocol";

function image(sectors = 40): PreparedImage {
  const frames = sectors * 510 - 7;
  const bytes = Uint8Array.from({ length: sectors * 8192 }, (_, i) => (i * 7 + 3) & 255);
  const stemChecksums = planarStemChecksums(bytes, sectors, frames);
  return { frames, sectorCount: sectors, sector: vi.fn(async seq => bytes.subarray(seq * 8192, (seq + 1) * 8192)),
    descriptor: { frames, sectorCount: sectors, blockCount: sectors * 16, sampleRate: 48000, channels: 2, bitDepth: 16,
      bpmQ8: 0, downbeatFrame: 0, originalFrames: [frames,frames,frames,frames], stemChecksums,
      songChecksum: songChecksumFromStems(stemChecksums), formatMajor: 1, formatMinor: 3,
      title: "Stream proof", artist: "", contentId: new Uint8Array(16) } };
}
async function setup(opts: ConstructorParameters<typeof MockLibraryDevice>[0] = {}) {
  const dev = new MockLibraryDevice({ totalBlocks: 16000, stream: true, ...opts });
  const client = new LibraryClient(dev);
  client.capabilityFlags = dev.capabilityFlags;
  await client.info();
  return { dev, client };
}

describe("every st79 firmware fixture", () => {
  it.each([
    [streamHeader(1,7,0x12345678), "A6 59 01 00 07 00 00 00 78 56 34 12 DF 0E C3 84"],
    [streamHeader(2,6), "A6 59 02 00 06 00 00 00 00 00 00 00 8C ED 77 2D"],
    [FU_QUERY, "A6 59 03 00 00 00 00 00 00 00 00 00 35 8F DA 04"],
    [FU_CLOSE, "A6 59 04 00 01 00 00 00 00 00 00 00 D2 94 AC 2A"],
    [buildRequest(OP.STREAM,encodeStreamOpen(0)), "4C 0E 08 00 00 00 00 00 00 00 00 00 1E DA 26 2A"],
    [buildRequest(OP.XSTATS), "4C 0F 00 00 2F 9E 1D F4"],
  ])("header/request %s", (actual, expected) => { expect(hex(actual)).toBe(expected); });
  it("DATA payload and both CRCs", () => {
    const payload = Uint8Array.from({length:8192},(_,i)=>(7*i+3)&255);
    expect(crc32(payload)).toBe(0xb65ef7bf);
    expect(hex(dataFrame(0,payload).subarray(0,16))).toBe("A6 59 01 00 00 00 00 00 BF F7 5E B6 F2 02 8F F3");
    expect(dataFrame(0,payload).subarray(16)).toEqual(payload);
  });
  it.each([
    [0,0,5,42,"A7 00 00 05 2A 00 00 00 D6 F1 C5 C2"],
    [1,0,6,6,"A7 01 00 06 06 00 00 00 34 90 F6 C9"],
    [2,1,4,2,"A7 02 01 04 02 00 00 00 3B 9D E0 C6"],
    [3,7,6,3,"A7 03 07 06 03 00 00 00 97 41 B2 74"],
    [3,11,6,5,"A7 03 0B 06 05 00 00 00 30 DE 1B 26"],
  ])("ack status %s reason %s", (status,reason,free,nextSeq,fixture) => {
    const a = {status,reason,free,nextSeq}; expect(hex(buildAck(a))).toBe(fixture);
    expect(new AckParser().feed(fromHex(fixture))).toEqual([a]);
  });
  it("STREAM OK and BAD_SEQ replies", () => {
    const ok = fromHex("6C 0E 00 10 00 00 00 00 00 06 00 03 00 00 04 10 20 10 0C 01 00 27 04 C4 4A");
    expect(parseStreamOpen(parseReply(ok).payload)).toEqual({nextSeq:0,window:6,burst:3,rxChunk:1024,frameBytes:8208,headerBytes:16,ackBytes:12,streamVersion:1});
    expect(buildReply(OP.STREAM,0,parseReply(ok).payload)).toEqual(ok);
    const bad = fromHex("6C 0E 15 08 00 00 00 00 00 01 00 00 00 69 5A 2E E6");
    expect(parseReply(bad)).toMatchObject({op:14,status:21}); expect(buildReply(14,21,parseReply(bad).payload)).toEqual(bad);
  });
  it("canonical control frames contain no legacy command byte", () => {
    for (const frame of [FU_QUERY,FU_CLOSE]) for (const b of [0x50,0x52,0x57,0x4d,0x46,0x58,0x51,0x55,0x4c]) expect(frame.includes(b)).toBe(false);
  });
  it("INFO extension preserves all older bytes and XSTATS contains 24 words", async () => {
    const {dev} = await setup(); const p = dev.infoPayload(); const i = parseInfo(p);
    expect(i).toMatchObject({streamVersion:1,streamWindow:6,streamRxChunkMax:1024}); expect(encodeInfo(i)).toEqual(p);
    const x = Object.fromEntries(XSTATS_KEYS.map((k,n)=>[k,n*123])) as ReturnType<typeof parseXStats>;
    expect(parseXStats(encodeXStats(x))).toEqual(x); expect(()=>parseXStats(new Uint8Array(95))).toThrow();
  });
  it("acks fragmented at every boundary, garbage and damaged CRC resynchronise", () => {
    const a = {status:0,reason:0,free:5,nextSeq:42}, frame = buildAck(a);
    for (let split=1;split<12;split++) { const parser = new AckParser(); expect(parser.feed(frame.subarray(0,split))).toEqual([]); expect(parser.feed(frame.subarray(split))).toEqual([a]); }
    const parser = new AckParser(); const bad = frame.slice(); bad[11] = (bad[11] ?? 0)^1;
    const bytes = new Uint8Array(25); bytes[0]=0x99; bytes.set(bad,1); bytes.set(frame,13);
    expect(parser.feed(bytes)).toEqual([a]); expect(parser.ackResyncBytes).toBe(13);
  });
});

describe("window, ownership, recovery and fallback", () => {
  it("40-sector commit follows DONE, one END, full window and verified progress", async () => {
    const {dev,client}=await setup(); const progress:number[]=[];
    const out=await uploadSong(client,image(),{expectGeneration:0,onProgress:p=>progress.push(p.bytesSent)});
    expect(dev.order).toEqual([1]); expect(dev.maxOutstanding).toBe(6); expect(dev.endCount).toBe(1);
    expect(dev.received.includes(0x55)).toBe(false); expect(progress).toEqual([...progress].sort((a,b)=>a-b));
    expect(progress.every(n=>n%8192===0)).toBe(true); expect(progress.at(-1)).toBe(40*8192);
    expect(out.xstats).toMatchObject({mode:2,sectors:40}); expect(out.companion.fellBackToU).toBe(false);
    expect(out.companion).toMatchObject({transferPath:"st79",negotiatedWindow:6,st79MaxNextSeq:40,uSectors:0,uRetries:0,fastUploadEligible:true});
    expect(out.companion.negotiations).toEqual([{firstSeq:0,nextSeq:0,window:6,burst:3,rxChunk:1024,frameBytes:8208,headerBytes:16,ackBytes:12,streamVersion:1}]);
    expect(out.companion.wallBytesPerSecond).toBeCloseTo(40*8192*1000/out.companion.wallMs,8);
    expect(dev.streamActive).toBe(false); expect(client.sent.indexOf(OP.COMMIT)).toBeGreaterThan(client.sent.indexOf(OP.STREAM));
  });
  it("shared command lock prevents a live keepalive interleaving", async () => {
    const {dev,client}=await setup({verifyDelayMs:4});
    let illegal=false; const write=dev.write.bind(dev);
    dev.write=async bytes=>{ if(dev.streamActive && bytes[0]!==0xa6) illegal=true; await write(bytes); };
    const io={write:dev.write.bind(dev),drain:dev.drain.bind(dev)} as unknown as Sp1Transport;
    const session=new Sp1Session(io); session.lock.run=dev.run.bind(dev);
    session.startKeepalive(30);
    try { await uploadSong(client,image(),{expectGeneration:0}); } finally { session.stopKeepalive(); }
    expect(illegal).toBe(false); expect(dev.order).toEqual([1]);
  });
  it("damage resends cached frames without extra image reads", async () => {
    const {dev,client}=await setup({damageSeq:2}); const img=image();
    const out=await uploadSong(client,img,{expectGeneration:0});
    expect(out.companion.resends).toBe(1); expect(vi.mocked(img.sector).mock.calls).toHaveLength(40);
    expect(dev.order).toEqual([1]);
  });
  it("lost cumulative acks provoke QUERY, then finish", async () => {
    const {dev,client}=await setup({dropAcks:2}); const out=await uploadSong(client,image(),{expectGeneration:0});
    expect(out.companion.queries).toBeGreaterThan(0); expect(dev.order).toEqual([1]);
  });
  it("RESEND after END resends the unverified cache tail and exactly one new END", async () => {
    const {dev,client}=await setup({resendAfterEnd:true}); const img=image(6);
    const out=await uploadSong(client,img,{expectGeneration:0});
    expect(dev.endCount).toBe(2); expect(out.companion.resends).toBe(1);
    expect(vi.mocked(img.sector).mock.calls).toHaveLength(6); expect(dev.order).toEqual([1]);
  });
  it("negotiated three-slot window, chunk runs, and fixed buffer reuse", async () => {
    const {dev,client}=await setup({streamWindow:3}); const img=image();
    const bytes=new Uint8Array(40*8192);
    for(let seq=0;seq<40;seq++)bytes.set(await img.sector(seq),seq*8192);
    vi.mocked(img.sector).mockClear();
    img.sectors=vi.fn(async(from,count)=>bytes.subarray(from*8192,(from+count)*8192));
    const buffers=new Set<Uint8Array>(); const write=dev.write.bind(dev);
    dev.write=async b=>{if(b.length===8208)buffers.add(b); await write(b);};
    const out=await uploadSong(client,img,{expectGeneration:0});
    expect(out.companion.negotiatedWindow).toBe(3); expect(out.companion.negotiations[0]?.window).toBe(3);
    expect(dev.maxOutstanding).toBe(3); expect(buffers.size).toBeLessThanOrEqual(12);
    expect(img.sector).not.toHaveBeenCalled(); expect(img.sectors).toHaveBeenCalled(); expect(dev.order).toEqual([1]);
  });
  it("invalid negotiated geometry sends canonical CLOSE then falls back", async () => {
    const {dev,client}=await setup(); const read=dev.read.bind(dev);
    dev.read=async n=>{const b=await read(n); if(dev.streamActive&&n===20){b[12]=15; /* invalid header size */
      const full=buildReply(OP.STREAM,0,b.subarray(0,16)); return full.subarray(5); } return b;};
    const out=await uploadSong(client,image(),{expectGeneration:0});
    expect(out.companion.fellBackToU).toBe(true); expect(dev.writes.some(b=>hex(b)===hex(FU_CLOSE))).toBe(true); expect(dev.order).toEqual([1]);
  });
  it("CLOSED stalls recover at verified nextSeq after 600 ms", async () => {
    const {dev,client}=await setup({closeAtSeq:3}); const out=await uploadSong(client,image(),{expectGeneration:0});
    expect(client.sent.filter(op=>op===OP.STREAM)).toHaveLength(2); expect(out.companion.fellBackToU).toBe(false);
    expect(dev.order).toEqual([1]); expect(out.companion.wallMs).toBeGreaterThanOrEqual(600);
  });
  it.each([[3,7],[1,8]])("%s closes (reason %s) fall back silently to U", async (closeCount,closeReason) => {
    const {dev,client}=await setup({closeAtSeq:3,closeCount,closeReason});
    const out=await uploadSong(client,image(),{expectGeneration:0});
    expect(out.companion.fellBackToU).toBe(true); expect(dev.received.includes(0x55)).toBe(true); expect(dev.order).toEqual([1]);
    expect(out.companion.transferPath).toBe("mixed-st79-u"); expect(out.companion.uSectors).toBe(37);
    expect(out.companion.negotiatedWindow).toBe(6); expect(out.companion.fallbacks).toHaveLength(1);
    expect(out.companion.fallbacks[0]).toMatchObject({fromSeq:3,code:closeReason});
    expect(out.companion.fallbacks[0]?.reason.length).toBeGreaterThan(0);
  });
  it("UNKNOWN_OP opening STREAM falls back to U", async () => {
    const {dev,client}=await setup({stream:false}); client.capabilityFlags|=CAP_FLAG.FAST_UPLOAD;
    client.negotiatedInfo={...parseInfo(dev.infoPayload()),streamVersion:1,streamWindow:6};
    const out=await uploadSong(client,image(),{expectGeneration:0});
    expect(out.companion.fellBackToU).toBe(true); expect(dev.order).toEqual([1]); expect(out.xstats).toBeNull();
  });
  it.each([[0,1,6,false],[8192,0,6,false],[8192,2,6,false],[8192,1,0,false],[8192,1,6,true]])("gate %s/%s/%s", (flags,streamVersion,streamWindow,want) => {
    const i=parseInfo(new MockLibraryDevice().infoPayload()); expect(useFastUpload(flags,{...i,streamVersion,streamWindow})).toBe(want);
  });
  it("bit 13 clear sends no STREAM, even with st79 INFO", async () => {
    const {dev,client}=await setup(); client.capabilityFlags=CAP_FLAG.MULTI_SONG;
    const out=await uploadSong(client,image(),{expectGeneration:0}); expect(client.sent).not.toContain(OP.STREAM); expect(dev.order).toEqual([1]);
    expect(out.companion).toMatchObject({transferPath:"u",fastUploadEligible:false,negotiatedWindow:null,st79MaxNextSeq:0,uSectors:40});
    expect(out.companion.fallbacks).toEqual([]);
  });
  it.each([true,false])("BAD_SEQ hashValid=%s reopens or ABORTs and restarts", async hashValid=> {
    const {dev,client}=await setup({badSeqHashValid:hashValid}); await uploadSong(client,image(),{expectGeneration:0});
    expect(dev.order).toEqual([1]); expect(client.sent.includes(OP.ABORT)).toBe(!hashValid);
    expect(client.sent.filter(op=>op===OP.BEGIN)).toHaveLength(hashValid?1:2);
  });
  it("cancel sends CLOSE, waits, then ABORT; catalog stays empty", async () => {
    const {dev,client}=await setup({verifyDelayMs:4}); const ctl=new AbortController();
    const write=dev.write.bind(dev); dev.write=async bytes=>{await write(bytes); if(bytes.length===8208)ctl.abort();};
    await expect(uploadSong(client,image(),{expectGeneration:0,signal:ctl.signal})).rejects.toMatchObject({name:"AbortError"});
    expect(dev.writes.some(b=>hex(b)===hex(FU_CLOSE))).toBe(true); expect(client.sent).toContain(OP.ABORT); expect(dev.order).toEqual([]);
  });
  it("recovery status retries once at 600 ms without releasing the lock", async () => {
    let fail=true;
    const {dev,client}=await setup({closeAtSeq:3,onRequest:op=>{if(op===OP.UPLOAD_STATUS&&fail){fail=false;return "drop";} return undefined;}});
    const out=await uploadSong(client,image(),{expectGeneration:0});
    expect(client.sent.filter(op=>op===OP.UPLOAD_STATUS)).toHaveLength(2);
    expect(out.companion.wallMs).toBeGreaterThanOrEqual(1200); expect(dev.order).toEqual([1]);
  });
  it("two lost recovery replies are unknown outcome, never COMMIT or ABORT", async () => {
    const {dev,client}=await setup({closeAtSeq:3,onRequest:op=>op===OP.UPLOAD_STATUS?"drop":undefined});
    await expect(uploadSong(client,image(),{expectGeneration:0})).rejects.toBeInstanceOf(LinkError);
    expect(client.sent).not.toContain(OP.COMMIT); expect(client.sent).not.toContain(OP.ABORT); expect(dev.order).toEqual([]);
  });
  it("cache exceptions recover into U rather than failing the stream upload", async () => {
    const {dev,client}=await setup(); const img=image(); const sector=img.sector; let fail=true;
    img.sector=async seq=>{if(fail){fail=false; throw new Error("transient IndexedDB failure");}return sector(seq);};
    const out=await uploadSong(client,img,{expectGeneration:0}); expect(dev.order).toEqual([1]); expect(out.songId).toBe(1);
  });
  it("mock assembles one-byte fragments across every DATA boundary", async () => {
    const {dev,client}=await setup(); await client.begin(0,16); await client.streamOpen(0);
    const f=dataFrame(0,await image(1).sector(0)); for(const byte of f)await dev.write(Uint8Array.of(byte));
    await dev.write(streamHeader(2,1)); const parser=new AckParser(); let done=false;
    for(let n=0;n<10&&!done;n++)done=parser.feed(await dev.readAvailable(20)).some(a=>a.status===1);
    expect(done).toBe(true);
  });
  it("mock accepts DATA split at every header boundary", async () => {
    for(let split=1;split<=16;split++) {
      const {dev,client}=await setup(); await client.begin(0,16); await client.streamOpen(0); const f=dataFrame(0,await image(1).sector(0));
      await dev.write(f.subarray(0,split)); await dev.write(f.subarray(split)); await dev.write(streamHeader(2,1));
      const parser=new AckParser(); let done=false;
      for(let n=0;n<10&&!done;n++) done=parser.feed(await dev.readAvailable(20)).some(a=>a.status===1);
      expect(done).toBe(true); expect(dev.upload?.nextSeq).toBe(1);
    }
  });
  it("four seconds of outstanding silence queries at most once per second", async () => {
    vi.useFakeTimers({toFake:["setTimeout","clearTimeout","Date","performance"]});
    try {
      const dev=new MockLibraryDevice(); // deliberately no stream receiver/ACKs
      const work=streamSectors(dev,image(40),0,6,()=>{});
      await vi.advanceTimersByTimeAsync(4300); const r=await work;
      expect(r.outcome).toBe("silent"); expect(r.queries).toBe(3);
      expect(dev.writes.filter(b=>b.length===8208)).toHaveLength(6);
      expect(dev.writes.some(b=>b[2]===2)).toBe(false);
    } finally { vi.useRealTimers(); }
  });
  it("after END, even cancellation writes nothing until the 15-second deadline", async () => {
    vi.useFakeTimers({toFake:["setTimeout","clearTimeout","Date","performance"]});
    try {
      const dev=new MockLibraryDevice(); const ctl=new AbortController(); const write=dev.write.bind(dev);
      dev.write=async bytes=>{await write(bytes); if(bytes[2]===2)ctl.abort();};
      const work=streamSectors(dev,image(1),0,6,()=>{},ctl.signal);
      await vi.advanceTimersByTimeAsync(15100); const r=await work;
      expect(r.outcome).toBe("silent"); expect(r.cancelled).toBe(true); expect(r.queries).toBe(0);
      expect(dev.writes.map(b=>b[2])).toEqual([1,2]);
    } finally { vi.useRealTimers(); }
  });
});

describe("event-driven transport and measured diagnostics", () => {
  it("readAvailable wakes directly on pump input, timeout and disconnect", async () => {
    let push: ((v:{value?:Uint8Array;done:boolean})=>void)|undefined;
    const port:SerialLikePort={readable:{getReader:()=>({read:()=>new Promise(resolve=>{push=resolve;}),cancel:async()=>{push?.({done:true});},releaseLock:()=>{}})},
      writable:{getWriter:()=>({write:async()=>{},releaseLock:()=>{}})},open:async()=>{},close:async()=>{}};
    const io=new Sp1Transport(port); const got=io.readAvailable(1000); push?.({value:Uint8Array.of(0xa7,1),done:false});
    expect(await got).toEqual(Uint8Array.of(0xa7,1)); expect(await io.readAvailable(1)).toHaveLength(0);
    const lost=io.readAvailable(1000); push?.({done:true}); await expect(lost).rejects.toThrow(/disconnected/); await io.close();
  });
  it("verified rate uses a two-second measurement, not a target", () => {
    const rate=new VerifiedRate(0,100000); expect(rate.update(0,0)).toBe(100000);
    expect(rate.update(50000,500)).toBe(100000); expect(rate.update(200000,2000)).toBe(100000);
    expect(rate.update(400000,2500)).toBe(175000);
  });
  it("report includes device words, host counters, size and browser/OS", async () => {
    const {client}=await setup(); const out=await uploadSong(client,image(2),{expectGeneration:0}); const report=uploadReport(out,"Chromium / Linux");
    expect(report).toContain('"totalBytesPerSecond":'); expect(report).toContain('"ackResyncBytes":'); expect(report).toContain("16384 bytes"); expect(report).toContain("Chromium / Linux");
    expect(report).toContain("Transfer path: st79"); expect(report).toContain("Negotiated window: 6");
    expect(report).toContain("Actual end-to-end throughput (BEGIN → COMMIT):"); expect(report).toContain("Fallback reasons: none");
    for(const key of XSTATS_KEYS)expect(report).toContain(`"${key}":`);
  });
});