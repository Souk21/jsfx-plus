#!/usr/bin/env perl
# Sets @version and @changelog in reaper_jsfxplus.ext from the first section of CHANGELOG.md.
# Run it before committing and tagging a release.
use strict;
use warnings;
use FindBin;

my $changelog = "$FindBin::Bin/../CHANGELOG.md";
my $ext = "$FindBin::Bin/reaper_jsfxplus.ext";

sub slurp {
  open my $f, '<', $_[0] or die "$_[0]: $!\n";
  local $/;
  my $text = <$f>;
  $text =~ s/\r\n/\n/g;
  return $text;
}

my ($version, $notes) = slurp($changelog) =~ /^# (\d\S*)[^\n]*\n(.*?)(?=^# |\z)/ms
  or die "No version found in $changelog\n";

# ReaPack shows plain text
$notes =~ s/^#+ +(.*)$/$1:/mg;
$notes =~ s/\[([^\]]*)\]\([^)]*\)/$1/g;
$notes =~ s/\*\*(.+?)\*\*/$1/g;
$notes =~ s/`//g;
$notes =~ s/^\s+|\s+$//g;
$notes =~ s/\n{3,}/\n\n/g;
die "No changes listed for $version in $changelog\n" if $notes eq '';
$notes =~ s/^(?=.)/  /mg;

my $text = slurp($ext);
$text =~ s/^\@version .*$/\@version $version/m or die "No \@version in $ext\n";
$text =~ s/^\@changelog\n.*?(?=^\@)/\@changelog\n$notes\n/ms or die "No \@changelog in $ext\n";

open my $out, '>', $ext or die "$ext: $!\n";
print $out $text;
close $out or die "$ext: $!\n";
print "Updated to $version\n";
