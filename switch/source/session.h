// The signed-in session across restarts. Call in this order; see session.cpp.
#pragma once
struct Module;
#ifdef __cplusplus
extern "C" {
#endif
void session_open(void);               // before the engine can ask who is signed in
void session_listen(struct Module* engine);
void session_restore(struct Module* engine);
void session_save(struct Module* engine);
#ifdef __cplusplus
}
#endif
