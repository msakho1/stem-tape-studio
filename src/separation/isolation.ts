/** Isolation belongs to uploader HTML only, never payment/API documents. */
export function isolateUploader(request: Request, response: Response): Response {
  const path = new URL(request.url).pathname.replace(/\/$/, "");
  if (path !== "/device" || !response.headers.get("content-type")?.includes("text/html")) return response;
  const headers = new Headers(response.headers);
  headers.set("Cross-Origin-Opener-Policy", "same-origin");
  headers.set("Cross-Origin-Embedder-Policy", "require-corp");
  return new Response(response.body, { status: response.status, statusText: response.statusText, headers });
}