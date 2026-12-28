/**
 * Типы SHam API.
 *
 * JSDoc-аннотации для удобства разработки. В Vue 3 с TypeScript их можно
 * конвертировать в настоящие интерфейсы, но здесь мы используем JSDoc для
 * документации и линтинга.
 */

/**
 * @typedef {Object} Chat
 * @property {string} id
 * @property {string} title
 * @property {string} [folderId]
 * @property {string} updated_at
 * @property {number} message_count
 */

/**
 * @typedef {Object} Message
 * @property {string} id
 * @property {string} role        // 'user' | 'assistant' | 'system'
 * @property {string} content
 * @property {string[]} [images]  // data-URL
 * @property {string} [reasoning]
 * @property {string} [kind]      // 'content' | 'reasoning'
 * @property {string} [callId]
 * @property {boolean} [isError]
 */

/**
 * @typedef {Object} Tool
 * @property {string} name
 * @property {string} description
 * @property {boolean} enabled
 * @property {'local'|'mcp'} kind
 */

/**
 * @typedef {Object} Folder
 * @property {string} id
 * @property {string} name
 * @property {string} [parentId]
 * @property {string} [created_at]
 */

/**
 * @typedef {Object} Config
 * @property {Object} [llm]
 * @property {boolean} [llm.vision]
 * @property {Object} [tools]
 * @property {string[]} [tools.default_enabled]
 */

/**
 * @typedef {Object} ApiResponse<T>
 * @property {T} data
 * @property {string} status
 */

/**
 * @typedef {Object} ChatHistory
 * @property {string} chatId
 * @property {Message[]} messages
 */
