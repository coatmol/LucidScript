// @ts-check

/** @type {import('@docusaurus/types').Config} */
const config = {
  title: 'LucidScript',
  tagline: 'An embeddable language with an explicit value and error model',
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
        {to: '/', label: 'Language', position: 'left'},
      ],
    },
    footer: {
      style: 'dark',
      copyright: 'Documents the language implemented in this repository.',
    },
  },
};

module.exports = config;
