import {describe,it,expect,vi,afterEach} from "vitest";
import {SUPPORT_TIERS,SUPPORT_PRODUCT,parseSupportAmount} from "../support";
import {startSupport} from "../../lib/commerce.server";
afterEach(()=>{vi.unstubAllGlobals();vi.unstubAllEnvs();});
describe("project support amounts",()=>{
  it("offers the owner's $6/$10/$25 tiers",()=>{expect(SUPPORT_TIERS.map(t=>t.amount)).toEqual([600,1000,2500]);});
  it("preserves custom cents without floating point truncation",()=>{expect(parseSupportAmount("12.34")).toBe(1234);expect(parseSupportAmount("6")).toBe(600);expect(parseSupportAmount("10.5")).toBe(1050);});
  it("rejects invalid and out-of-range amounts",()=>{for(const invalid of ["-1","0","0.49","10000.01","1.001","NaN","1e3",""])expect(()=>parseSupportAmount(invalid)).toThrow();});
  it("uses the $6 catalog price, one-time mode and on-site payment entry",async()=>{
    vi.stubEnv("STRIPE_SECRET_KEY","sk_live_fixture_not_a_credential");vi.stubEnv("STRIPE_PUBLISHABLE_KEY","pk_live_fixture_not_a_credential");
    const bodies:URLSearchParams[]=[];
    vi.stubGlobal("fetch",vi.fn(async(_url:string,init:RequestInit)=>{bodies.push(init.body as URLSearchParams);return Response.json({id:"cs_live_fixture",client_secret:"fixture"});}));
    const result=await startSupport({amount:600,email:"test@example.com",requestId:"fixture",origin:"http://localhost:8080"});
    expect(bodies[0]?.get("line_items[0][price]")).toBe(SUPPORT_TIERS[0].price);
    expect(bodies[0]?.get("mode")).toBe("payment");expect(bodies[0]?.get("ui_mode")).toBe("elements");expect(result.total).toBe(600);
  });
  it("creates a stored custom price with exact cents, never inline price_data",async()=>{
    vi.stubEnv("STRIPE_SECRET_KEY","sk_live_fixture_not_a_credential");vi.stubEnv("STRIPE_PUBLISHABLE_KEY","pk_live_fixture_not_a_credential");
    const bodies:URLSearchParams[]=[];
    vi.stubGlobal("fetch",vi.fn(async(url:string,init:RequestInit)=>{bodies.push(init.body as URLSearchParams);return Response.json(url.endsWith("/prices")?{id:"price_fixture"}:{id:"cs_live_fixture",client_secret:"fixture"});}));
    const result=await startSupport({amount:1234,email:"test@example.com",requestId:"fixture",origin:"http://localhost:8080"});
    expect(bodies[0]?.get("unit_amount")).toBe("1234");expect(bodies[0]?.get("product")).toBe(SUPPORT_PRODUCT);
    expect(bodies[1]?.get("line_items[0][price]")).toBe("price_fixture");expect(bodies[1]?.has("line_items[0][price_data]")).toBe(false);expect(result.total).toBe(1234);
  });
});