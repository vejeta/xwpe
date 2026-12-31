/* we_javasrc.h -- what a Java source says of the classes javac makes of it.
 *
 * jdb and java name a class with its package, and a line by the class it was
 * compiled into (app.Main, app.Main$Inner, app.Main$1).  The user marks a line
 * of a file; this reads the file and gives that name.
 */
#ifndef WE_JAVASRC_H
#define WE_JAVASRC_H

#include <stddef.h>

typedef struct WpeJavaSource WpeJavaSource;

/** wpe_javasrc_read - Read the Java file @path.
 *
 * Only a regular file is read, so a pipe of that name never holds the editor.
 * A folder that does not answer is the caller's to ask about first.
 * Return: what it says, for wpe_javasrc_free; NULL when it cannot be read.
 */
WpeJavaSource *wpe_javasrc_read(const char *path);

/** wpe_javasrc_of_text - The same of the @len bytes at @text; @file: the
 * file's name without ".java", the class of a main with no class around it. */
WpeJavaSource *wpe_javasrc_of_text(const char *text, size_t len, const char *file);

/** wpe_javasrc_free - Let go of it; NULL is fine. */
void wpe_javasrc_free(WpeJavaSource *s);

/** wpe_javasrc_package - The package the file says it is in, "" for none. */
const char *wpe_javasrc_package(const WpeJavaSource *s);

/** wpe_javasrc_class_at - The class javac puts line @line into, without the
 * package: "Main", "Main$Inner", "Main$1".
 * Return: the name, or NULL when the line is in no class.
 */
const char *wpe_javasrc_class_at(const WpeJavaSource *s, int line);

/** wpe_javasrc_settle - Name the classes around line @line as the class files
 * in the folder @built are named, before wpe_javasrc_class_at is asked.
 *
 * javac does not number the classes without a name in the order they stand
 * in: one inside a lambda comes after those beside the lambda.  The lines
 * each class file holds tell which is which, so a breakpoint in any of them
 * stops.  A class file older than the source is not believed; a class none
 * tells of keeps the number counted.  Each class is asked for once, so what
 * was set by a name is cleared by it too.
 */
void wpe_javasrc_settle(WpeJavaSource *s, int line, const char *built);

/** wpe_javasrc_declares - Does the file declare the class @name, written as
 * wpe_javasrc_class_at gives it?
 */
int wpe_javasrc_declares(const WpeJavaSource *s, const char *name);

/** wpe_javasrc_declares_qualified - The same of a name with its package, as
 * jdb and java write a class: "com.x.Main$Inner".  The package must be the
 * file's own.
 */
int wpe_javasrc_declares_qualified(const WpeJavaSource *s, const char *qualified);

/** wpe_javasrc_simple_name - The class of @qualified without its package: the
 * part after the last dot, or all of it.  What a source file is named by.
 */
const char *wpe_javasrc_simple_name(const char *qualified);

/** wpe_javasrc_qualified - The name java and jdb know the class @cls of the
 * package @package by; @cls alone when the package is "".
 * Return: 0, or -1 with @out "" when it does not fit.
 */
int wpe_javasrc_qualified(const char *package, const char *cls, char *out, size_t n);

/** wpe_javasrc_root - The folder the packages lie in.
 * @dir: the folder of the file; @package: its package; @out, @n: receive it.
 *
 * For "/src/com/x" and "com.x" it is "/src": from there java finds com.x.Main
 * and javac the other packages.
 * Return: 0, or -1 with @out "" when the folder is not named as the package.
 */
int wpe_javasrc_root(const char *dir, const char *package, char *out, size_t n);

/** wpe_javasrc_option - The folder a javac option names.
 * @options: the compile options, parted by blanks; @names: the spellings of
 * the option, ended by NULL; @out, @n: receive the word after the last of
 * them, the one javac takes.
 * Return: 1 when the options hold it, else 0 with @out "".
 */
int wpe_javasrc_option(const char *options, const char *const *names, char *out,
                       size_t n);

#endif /* WE_JAVASRC_H */
