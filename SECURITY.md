# Security policy

memtex is experimental. `main` and the latest release get security fixes.

Do not open a public issue for a security problem. Report it on the
repository's **Security** tab (**Report a vulnerability**) with the affected
part and commit, a reproducing program or steps, what happens, your platform
and OpenUSD version. Expect an answer within two weeks.

Any code in the process can publish and read textures; memtex does not
separate parts of one process. A `memtex:/` path reads only a published
texture, never a file. A path or image description that crashes, hangs or
reads out of bounds is a bug. The exporters write to the paths the caller
gives. Report problems in OpenUSD, MaterialX or OpenImageIO to their projects.
