#ifndef SHELL_H
#define SHELL_H

#define MAX_ARGUMENTS 64

void execute_command (void);
void shell_prompt (void);
int shell_history_move (int direction);

#endif
