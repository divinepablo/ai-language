# The snapshot

The self-hosted compiler as MIR text, one file for each system. A build makes a compiler
from the one for its system, and that compiles `self-host/` (D-0052).

Do not edit these files. Replace them when `self-host/` or `stdlib/` is to use a feature that
they do not know:

1. Add the feature to the compiler without using it there, and commit.
2. Run `python tools/snapshot.py update` after a build, and commit the files.
3. Now `self-host/` and `stdlib/` can use it. Put a line `# after-freeze` into each file that
   does, because the C++ front end does not know the feature.

`bootstrap.snapshot` checks that each version was made this way.
