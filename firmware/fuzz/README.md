# Parser fuzz harnesses

These libFuzzer entry points cover the bounded JSON/mempool and Stratum/ckpool
boundaries. They are scaffolding for the dedicated parser-hardening phase, not a
claim that a continuous fuzz campaign has run. Build them with Clang,
AddressSanitizer, and UndefinedBehaviorSanitizer; retain corpus inputs only when
they are synthetic and redacted.
