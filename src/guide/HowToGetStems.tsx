import { Dialog, DialogContent, DialogDescription, DialogTitle, DialogTrigger } from "@/components/ui/dialog";

/** App links: owner-confirmed App Store listings. */
const APPS = {
  mp3Converter: "https://apps.apple.com/app/id1305099161",
  bandlab: "https://apps.apple.com/app/id968585775",
  musiclab: "https://apps.apple.com/app/id6479388279",
};

function App({ href, children }: { href: string; children: string }) {
  return (
    <a href={href} target="_blank" rel="noopener noreferrer" className="text-[var(--ink)] underline underline-offset-2">
      {children}
    </a>
  );
}

const step = "font-mono text-[11px] uppercase tracking-[0.18em] text-[var(--ink)]";
const body = "mt-1.5 font-mono text-[12px] leading-[1.75] text-[var(--ink-dim)]";

export function HowToGetStemsContent() {
  return (
    <div className="space-y-5">
      <p className={body}>Preparing music for STEM TAPE is simple and can be done directly on the website.</p>
      <div>
        <p className={step}>01 — Get your audio</p>
        <p className={body}>Find the song on YouTube and screen record it. Alternatively, use an existing audio file.</p>
      </div>
      <div>
        <p className={step}>02 — Convert to WAV</p>
        <p className={body}>Download <App href={APPS.mp3Converter}>MP3 Converter</App>.</p>
        <ul className={`${body} list-disc pl-5`}>
          <li>Import the screen recording from your photo album.</li>
          <li>Select the imported recording.</li>
          <li>Choose WAV as the output format.</li>
          <li>Convert and save the audio file.</li>
        </ul>
      </div>
      <div>
        <p className={step}>03 — Separate your stems</p>
        <p className={body}>Open the STEM TAPE uploader and select SEPARATE STEMS.</p>
        <ul className={`${body} list-disc pl-5`}>
          <li><App href={APPS.bandlab}>Import your audio file.</App></li>
          <li>{"\n"}</li>
        </ul>
        <p className={body}>{"\n"}</p>
        <ul className={`${body} list-disc pl-5`}>
          <li></li>
          <li></li>
          <li></li>
          <li></li>
        </ul>
        <p className={body}>{"\n"}</p>
      </div>
      <div>
        <p className={step}>04 — TRANSFER TO YOUR SP-1</p>
        <p className={body}>
          Prepare your separated stems directly within the STEM TAPE uploader.
          <br /><br />
          Connect your SP-1 via USB and transfer the prepared song to your device.
          <br /><br />
          If you already have separated stems, you can import them directly into their corresponding tracks.
        </p>
      </div>
      <p className={step}>You’re ready to play.</p>
    </div>
  );
}

/** Link + lightbox; opening it never touches uploader state. */
export function HowToGetStemsLink() {
  return (
    <Dialog>
      <DialogTrigger asChild>
        <button type="button" className="ml-auto font-mono text-[10px] uppercase tracking-[0.12em] text-[var(--ink-dim)] underline underline-offset-2 hover:text-[var(--ink)]">
          {"\n"}
        </button>
      </DialogTrigger>
      <DialogContent className="max-h-[85vh] w-[calc(100vw-2rem)] max-w-lg overflow-y-auto rounded-none border-[var(--ink)] bg-[var(--bench,white)]">
        <DialogTitle className="font-mono text-[16px] tracking-tight text-[var(--ink)]">HOW TO GET STEMS</DialogTitle>
        <DialogDescription className="sr-only">Steps for preparing four stems for STEM TAPE.</DialogDescription>
        <HowToGetStemsContent />
      </DialogContent>
    </Dialog>
  );
}

/** WAV conversion lightbox for the stem separation drawer header. */
export function HowToGetWavLink() {
  return (
    <Dialog>
      <DialogTrigger asChild>
        <button
          type="button"
          data-testid="separation-wav-help"
          className="font-mono text-[10px] uppercase tracking-[0.12em] text-[var(--ink-dim)] underline underline-offset-2 hover:text-[var(--ink)] text-left"
        >
          DON'T KNOW HOW TO GET A WAV.FILE?
        </button>
      </DialogTrigger>
      <DialogContent className="max-h-[85vh] w-[calc(100vw-2rem)] max-w-lg overflow-y-auto rounded-none border-[var(--ink)] bg-[var(--bench,white)]">
        <DialogTitle className="font-mono text-[16px] tracking-tight text-[var(--ink)]">HOW TO GET A WAV FILE</DialogTitle>
        <DialogDescription className="sr-only">Steps for getting and converting audio to a WAV file.</DialogDescription>
        <div className="space-y-5">
          <div>
            <p className={step}>01 — Get your audio</p>
            <p className={body}>Find the song on YouTube and screen record it. Alternatively, use an existing audio file.</p>
          </div>
          <div>
            <p className={step}>02 — Convert to WAV</p>
            <p className={body}>Download <App href={APPS.mp3Converter}>MP3 Converter</App>.</p>
            <ul className={`${body} list-disc pl-5`}>
              <li>Import the screen recording from your photo album.</li>
              <li>Select the imported recording.</li>
              <li>Choose WAV as the output format.</li>
              <li>Convert and save the audio file.</li>
            </ul>
          </div>
        </div>
      </DialogContent>
    </Dialog>
  );
}
