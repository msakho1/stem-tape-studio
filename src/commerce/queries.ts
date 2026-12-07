import { queryOptions } from "@tanstack/react-query";
import { getCheckoutConfig } from "@/lib/commerce.functions";

export const checkoutConfigQuery = () => queryOptions({
  queryKey:["sp1-checkout-config"], queryFn:() => getCheckoutConfig(), staleTime:30000,
});