# LucidScript documentation

Docusaurus site for LucidScript. The pages in `docs/` cover getting started, the language reference, tooling, and embedding. Add new pages to the appropriate section in `sidebars.js`.

## Run

From this directory, with Node.js 22 (the version used by CI):

```
npm ci
npm start
```

Use the local URL printed by Docusaurus. The site uses the `/LucidScript/` base path in both development and deployment.

To produce a static build:

```
npm run build
```

The output is `build/`. Preview it with `npm run serve`. Check that changed code examples still run with the `lucid` executable from the repository build.
