/** @type {import('@docusaurus/plugin-content-docs').SidebarsConfig} */
const sidebars = {
  docs: [
    'intro',
    {
      type: 'category',
      label: 'Learn',
      items: ['quickstart', 'tutorial', 'examples'],
    },
    {
      type: 'category',
      label: 'Language reference',
      items: ['syntax', 'types', 'values', 'modules'],
    },
    {
      type: 'category',
      label: 'Tooling',
      items: ['cli', 'editor', 'errors'],
    },
    'runtime',
  ],
};

module.exports = sidebars;
