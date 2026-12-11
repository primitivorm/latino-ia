#include "sesion_repl.h"

struct SesionRepl::Impl {};

SesionRepl::SesionRepl() : impl_(std::make_unique<Impl>()) {}

SesionRepl::~SesionRepl() = default;

bool SesionRepl::evaluar(const std::string&) { return true; }
