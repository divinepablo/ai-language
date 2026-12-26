# Sharing packages

A package is a Git repository with an `anvil.toml`. There is no registry: you publish by
pushing a tag, and use a package by naming its address and tag.

## Using one

```toml
[package]
name = "app"

[dependencies]
shapes = { git = "https://example.com/ana/shapes.git", rev = "v1.2.0" }
```

`anvil run`, or any other command that needs it, fetches the package once into
`build/packages/`. Its modules can then be imported with `use`, and so can those of the
packages it depends on. Fetching uses your `git`, so private repositories work if
`git clone` does.

`rev` is a tag or a commit, never a branch, so a build does not change unless
`anvil.toml` does. A tag can be moved by its owner. Use the full commit hash when that
matters to you:

```toml
shapes = { git = "https://example.com/ana/shapes.git", rev = "8c1f0b6e2d4a7f93b5c0d1e2f3a4b5c6d7e8f901" }
```

To upgrade, change `rev`. To work on a package and your program together, point at a
checkout with `shapes = { path = "../shapes" }` for the time being.

**One version of each package.** If two packages in a program ask for different revisions
of a third, `anvil` says so and stops, because modules carry no version in their names.
Bring them in line by changing one of the requests.

## Publishing one

1. Put `anvil.toml` at the root of the repository, with a `name`. It needs no
   `src/main.anv`.
2. Put the modules in `src/`. All packages share one space of module names, so start with
   the package's own: `src/shapes.anv`, or `src/shapes/circle.anv` for `shapes.circle`.
3. Mark what others should use with `pub`, and write a comment above it for `anvil doc`.
   Everything else stays private to its module.
4. Run `anvil test` and `anvil fmt --check`.
5. Tag and push:

   ```console
   $ git tag v1.2.0
   $ git push origin v1.2.0
   ```

Number versions as in [semantic versioning](https://semver.org): a new major version when
something that worked may stop working, a minor one for additions, a patch for fixes. Never
move a tag that others may use.

Packages run no code when they are fetched or built. They do run as part of your program,
so read what you depend on.
