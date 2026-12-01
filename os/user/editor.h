#ifndef EDITOR_H
#define EDITOR_H

/** @file
 * @brief RAM-only document editor and script runner.
 * @defgroup editor Document editor
 * The editor keeps one 12-line, 80-column document in user memory. It can
 * load and save files but never writes through the document buffer.
 * @{
 */

/** @brief Process one line of editor input.
 *
 * @param line NUL-terminated input line.
 * @return 1 to stay in the editor, 0 after `.quit`.
 */
int editor_line(char *line);
/** @brief Run the current document as a script. */
void script_run(void);
/** @brief Load a file into the editor, or keep the current document.
 *
 * @param path File to load, or 0/empty to resume the current document.
 * @return 0; a missing file leaves an empty document with the name set.
 */
int editor_open(const char *path);
/** @brief Save the document to its current file.
 *
 * @return 0 on success, or -1 when no file name is set or writing fails.
 */
int editor_save(void);
/** @brief Return the current document file name.
 *
 * @return File name, or an empty string for an unnamed document.
 */
const char *editor_name(void);

/** @} */

#endif
