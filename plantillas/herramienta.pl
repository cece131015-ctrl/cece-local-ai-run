# {{NOMBRE}} · {{HERRAMIENTA}} (Perl) - plugin de cece-local-ai-run
# Entrada (stdin): JSON con los argumentos; en una cadena de pasos, la salida del paso anterior.  Salida: stdout.
use strict; use warnings; use utf8;
binmode STDIN, ":utf8"; binmode STDOUT, ":utf8";
local $/; my $entrada = <STDIN> // "";
my ($texto) = $entrada =~ /"texto"\s*:\s*"([^"]*)"/;
$texto //= $entrada;
$texto =~ s/^\s+|\s+$//g;
print "Perl recibió: $texto\n";
