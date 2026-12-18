// @ts-check

/** @type {import('@docusaurus/types').Config} */
const config = {
  title: 'LucidScript',
  tagline: 'A small, statically typed language for embedding scripts',
  url: 'https://coatmol.github.io',
  baseUrl: '/LucidScript/',
  onBrokenLinks: 'throw',
  markdown: {
    hooks: {
      onBrokenMarkdownLinks: 'throw',
    },
  },
  presets: [
    [
      'classic',
      {
        docs: {
          routeBasePath: '/',
          sidebarPath: './sidebars.js',
        },
        blog: false,
        theme: {
          customCss: './src/css/custom.css',
        },
      },
    ],
  ],
  themeConfig: {
    navbar: {
      title: 'LucidScript',
      items: [
        {to: '/quickstart', label: 'Quickstart', position: 'left'},
        {to: '/syntax', label: 'Language reference', position: 'left'},
        {to: '/cli', label: 'Tooling', position: 'left'},
        {to: '/runtime', label: 'Embedding', position: 'left'},
        {href: 'https://github.com/coatmol/LucidScript', label: 'GitHub', position: 'right'},
      ],
    },
    footer: {
      style: 'dark',
      copyright: 'LucidScript documentation',
    },
  },
};

module.exports = config;
