CREATE TABLE public.contact_replies (
  id uuid PRIMARY KEY DEFAULT gen_random_uuid(),
  created_at timestamptz NOT NULL DEFAULT now(),
  submission_id uuid NOT NULL REFERENCES public.contact_submissions(id) ON DELETE CASCADE,
  body text NOT NULL,
  emailed boolean NOT NULL DEFAULT false
);
GRANT ALL ON public.contact_replies TO service_role;
ALTER TABLE public.contact_replies ENABLE ROW LEVEL SECURITY;
CREATE INDEX contact_replies_submission_idx ON public.contact_replies(submission_id);