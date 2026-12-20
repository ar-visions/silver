Never make or keep secret plans. Tell the user what you will do before acting. Save project memory only when the user explicitly asks.
# agi

agi's own memory (root AGENTS.md's rules hold here).

## Authors at the generative stage — live list (Dec 4 2026)

1. OPEN (Dec 4, his) the network infers author-likeness in its
   own writing, not only in text it trained on. The agi seed
   (agi/model.py, train.py, removed in 95f8cbc) had a router
   (softmax over authors, at block 3) gating a rank 4 module per
   author; read Dec 4, three faults: no slot
   for the backbone (common words forced onto authors); the router
   can turn into a plain label classifier (modules near zero, no
   check); half the steps gave the modules the true shares, so the
   router never trained on its own weights. The four parts, in
   this order:
   a. the backbone slot: one more router weight, "nobody in
      particular"; common word runs credit it, never an author.
   b. targets from cause: each word's drop in probability with an
      author's module switched off is that author's target; an
      author's share is their gains over all authors' gains.
   c. training on its own writing: the model writes, the head
      reads those states, against the targets of b.
   d. the proof where the truth is known: synthetic authors with
      set word tastes (Nov 4: 60% against 12.5% chance on the
      model's own words), then the omission test on real authors.
   Also his: generated supplements filtered by users strengthen
   the authors: tagged derived (less weight), never in the
   omission test, never generated from generated text.

   LLM generative filters are smaller models that generate tagged
   variants for the larger model to train on. Users pick the
   responses, and the original authorship always carries forward.
