import workerUrl from "./separation.worker.ts?worker&url";

/** Blob workers inherit document COEP; a bare static worker response may not. */
export function createSeparationWorker(): Worker {
  const entry = new URL(workerUrl, location.origin).href;
  const url = URL.createObjectURL(new Blob([`import ${JSON.stringify(entry)};`], { type: "text/javascript" }));
  try {
    const worker = new Worker(url, { type: "module" });
    const terminate = worker.terminate.bind(worker);
    worker.terminate = () => { URL.revokeObjectURL(url); terminate(); };
    return worker;
  } catch (error) {
    URL.revokeObjectURL(url);
    throw error;
  }
}