#ifndef SESION_REPL_H
#define SESION_REPL_H

#include <memory>
#include <string>

class SesionRepl {
public:
    SesionRepl();
    ~SesionRepl();

    bool evaluar(const std::string& celda);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

#endif  // SESION_REPL_H
