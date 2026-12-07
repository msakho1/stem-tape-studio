import { z } from "zod";

export const SUPPORT_PRODUCT = "prod_VlRDwvZdmurNcw";
export const SUPPORT_TIERS = [
  {amount:600,label:"$6",note:"buy the engineer a coffee",price:"price_1UjuKlBiGQjNxzb7OWj2V6LV"},
  {amount:1000,label:"$10",note:"keeps the tape rolling",price:"price_1UjuKlBiGQjNxzb7R4inDO3m"},
  {amount:2500,label:"$25",note:"fund the next firmware experiment",price:"price_1UjuKmBiGQjNxzb7Ba2nRSyq"},
] as const;

export const supportAmountSchema = z.number().int().min(50).max(1000000);
export function parseSupportAmount(input:string): number {
  const dollars=input.trim().replace(/^\$/,"").replace(/,/g,"").trim();
  if (!/^\d+(\.\d{1,2})?$/.test(dollars)) throw new Error("Enter a USD amount with no more than two decimal places.");
  const [whole,fraction=""] = dollars.split(".");
  const cents=Number(whole)*100+Number(fraction.padEnd(2,"0"));
  if (!supportAmountSchema.safeParse(cents).success) throw new Error("Enter an amount between $0.50 and $10,000 USD.");
  return cents;
}