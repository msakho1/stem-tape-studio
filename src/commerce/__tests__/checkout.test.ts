import { afterEach, describe, expect, it, vi } from "vitest";
import { SP1, SHIPPING_ORIGIN, SP1_PARCEL } from "../catalog";
import { startCheckout, paymentStatus } from "../../lib/commerce.server";
import { signCheckout, signOrder, signSupport } from "../../orders/tracking";
const SECRET="x".repeat(64);
const REQ="4104045b-5f83-4f31-93ca-c381bda9a965";
const KEY=signCheckout(REQ,SECRET);

afterEach(()=>{vi.unstubAllGlobals();vi.unstubAllEnvs();});

describe("SP-1 guest checkout safety",()=>{
  it("charges the fixed $175 tax-inclusive price plus the re-read Shippo rate, not a browser price",async()=>{
    vi.stubEnv("STRIPE_SECRET_KEY","sk_live_fixture_not_a_credential");
    vi.stubEnv("STRIPE_PUBLISHABLE_KEY","pk_live_fixture_not_a_credential");
    vi.stubEnv("LOVABLE_API_KEY","fixture");vi.stubEnv("UDC_SHIPPO_API_KEY","fixture");vi.stubEnv("ORDER_LINK_SECRET",SECRET);
    const calls:Array<{url:string;body:URLSearchParams}>=[];
    vi.stubGlobal("fetch",vi.fn(async(url:string,init?:RequestInit)=>{
      if (url.includes("/prices/")) return Response.json({active:true,unit_amount:17500,currency:"usd",tax_behavior:"inclusive",livemode:true});
      if (url.includes("checkout/sessions?")) return Response.json({data:[],has_more:false});
      if (url.endsWith("tax/settings")) return Response.json({status:"active"});
      if (url.endsWith("/account")) return Response.json({charges_enabled:true});
      if (url.includes("/shipments/")) return Response.json({object_id:"a".repeat(32),object_created:new Date().toISOString(),address_from:SHIPPING_ORIGIN,address_to:{name:"Test recipient",street1:"276 Fifth Avenue",city:"New York",state:"NY",zip:"10001",country:"US"},parcels:[SP1_PARCEL],test:false,rates:[{object_id:"b".repeat(32),amount:"6.29",currency:"USD",provider:"USPS",servicelevel:{name:"Ground Advantage"},test:false}]});
      calls.push({url,body:init?.body as URLSearchParams});
      return Response.json({id:"cs_live_fixture",client_secret:"fixture-session-client-secret"});
    }));
    const result=await startCheckout({shipmentId:"a".repeat(32),rateId:"b".repeat(32),email:"test@example.com",requestId:REQ,origin:"http://localhost:8080"});
    const session=calls.find(c=>c.url.endsWith("checkout/sessions"));
    expect(session?.body.get("line_items[0][price]")).toBe(SP1.priceId);
    expect(session?.body.get("line_items[0][quantity]")).toBe("1");
    expect(session?.body.get("shipping_options[0][shipping_rate_data][fixed_amount][amount]")).toBe("629");
    expect(session?.body.get("automatic_tax[enabled]")).toBe("true");
    expect(session?.body.get("permissions[update_shipping_details]")).toBe("server_only");
    expect(result.total).toBe(18129);
    expect(result.statusKey).toBe(KEY);
    expect(session?.body.get("metadata[request_id]")).toBe(REQ);
    expect(session?.body.get("return_url")).toBe(`http://localhost:8080/checkout/complete?session_id={CHECKOUT_SESSION_ID}&key=${KEY}`);
    expect(calls[1]?.body.get("collected_information[shipping_details][address][country]")).toBe("US");
  });
  it("refuses a new checkout once 3 units have sold",async()=>{
    vi.stubEnv("STRIPE_SECRET_KEY","sk_live_fixture_not_a_credential");
    vi.stubEnv("STRIPE_PUBLISHABLE_KEY","pk_live_fixture_not_a_credential");
    const sale={payment_status:"paid",metadata:{project:"stem-tape"},line_items:{data:[{price:{id:SP1.priceId}}]}};
    const created=vi.fn();
    vi.stubGlobal("fetch",vi.fn(async(url:string)=>{
      if (url.includes("/prices/")) return Response.json({active:true,unit_amount:17500,currency:"usd",tax_behavior:"inclusive",livemode:true});
      if (url.endsWith("tax/settings")) return Response.json({status:"active"});
      if (url.endsWith("/account")) return Response.json({charges_enabled:true});
      if (url.includes("checkout/sessions?")) return Response.json({data:[{id:"a",...sale},{id:"b",...sale},{id:"c",...sale}],has_more:false});
      created(url); return Response.json({});
    }));
    await expect(startCheckout({shipmentId:"a".repeat(32),rateId:"b".repeat(32),email:"t@example.com",requestId:"x",origin:"http://localhost:8080"})).rejects.toThrow("sold out");
    expect(created).not.toHaveBeenCalled();
  });
  it("does not claim an unpaid session is a completed payment or expose customer details",async()=>{
    vi.stubEnv("STRIPE_SECRET_KEY","fixture");vi.stubEnv("ORDER_LINK_SECRET",SECRET);
    vi.stubGlobal("fetch",vi.fn(async()=>Response.json({metadata:{project:"stem-tape",request_id:REQ},line_items:{data:[{price:{id:SP1.priceId}}]},payment_status:"unpaid",status:"open",amount_total:729,currency:"usd",customer_details:{email:"private@example.com"}})));
    const result=await paymentStatus("cs_live_fixture",KEY);
    expect(result.paid).toBe(false);
    expect(result).not.toHaveProperty("customer_details");
  });
  it("rejects payment status checks for another product",async()=>{
    vi.stubEnv("STRIPE_SECRET_KEY","fixture");vi.stubEnv("ORDER_LINK_SECRET",SECRET);
    vi.stubGlobal("fetch",vi.fn(async()=>Response.json({metadata:{project:"stem-tape",request_id:REQ},line_items:{data:[{price:{id:"other-price"}}]},payment_status:"paid"})));
    await expect(paymentStatus("cs_live_fixture",KEY)).rejects.toThrow("does not belong");
  });
  it("refuses payment status without the key issued to the buyer's own checkout",async()=>{
    vi.stubEnv("STRIPE_SECRET_KEY","fixture");vi.stubEnv("ORDER_LINK_SECRET",SECRET);
    const paid=(metadata:Record<string,string>)=>vi.stubGlobal("fetch",vi.fn(async()=>Response.json({id:"cs_live_fixture",metadata,line_items:{data:[{price:{id:SP1.priceId}}]},payment_status:"unpaid",status:"open",amount_total:18129,currency:"usd"})));
    paid({project:"stem-tape",request_id:REQ});
    for (const bad of ["","cs_live_fixture",signCheckout("11111111-1111-1111-1111-111111111111",SECRET),signOrder("cs_live_fixture",SECRET),signOrder(REQ,SECRET),signSupport(REQ,SECRET)])
      await expect(paymentStatus("cs_live_fixture",bad)).rejects.toThrow("could not be verified");
    await expect(paymentStatus("cs_live_fixture",KEY)).resolves.toMatchObject({paid:false,total:18129});
    paid({project:"stem-tape"}); // a checkout started before keys existed
    await expect(paymentStatus("cs_live_fixture",KEY)).rejects.toThrow("could not be verified");
    vi.stubEnv("ORDER_LINK_SECRET","");
    await expect(paymentStatus("cs_live_fixture",KEY)).rejects.toThrow("could not be verified");
  });
});